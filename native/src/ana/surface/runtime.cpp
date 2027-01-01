// Domain: ana-engine
#include "ana/surface/runtime.hpp"

#include "ana/evidence/completion.hpp"
#include "ana/evidence/revisor_provider.hpp"
#include "ana/surface/cards.hpp"
#include "ana/wire/tls_client.hpp"
#include "ana/wire/wire_provider.hpp"
#include "control_view/board.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::ana::surface {

namespace {

constexpr std::chrono::milliseconds kDriveEvery{2000};
constexpr std::chrono::milliseconds kCardsEvery{60000};
constexpr std::chrono::milliseconds kRefreshEvery{60000};
//1 回りで続けて進める上限。残りは次の回に回す
constexpr int kMaxRounds = 100;
constexpr const char* kNoIssuer = "通信の資格を発行する口が無いので、まだ何も送らない";

class NoDelegation final : public DelegationVault {
public:
	std::optional<std::string> proof(const std::string&, const Pin&, const std::string&) override { return std::nullopt; }
};

std::string new_id(std::string_view prefix) { return std::string(prefix) + "-" + shared::random_uuid(); }

lapilli::sqlite::Database open_db(const Config& config) {
	lapilli::sqlite::OpenOptions options;
	options.create = config.db_create;
	options.wal = true;
	return lapilli::sqlite::Database::open(config.db_path, options);
}

RuntimeDeps with_defaults(RuntimeDeps deps) {
	if (!deps.now) deps.now = shared::now_ms;
	if (!deps.log) deps.log = [](const std::string&) {};
	return deps;
}

//表示に効く所が同じか
bool same_item(const control_cards::CardSourceItem& a, const control_cards::CardSourceItem& b) {
	return a.source_kind == b.source_kind && a.source_key == b.source_key && a.summary == b.summary && a.human_action == b.human_action;
}

} // namespace

GateVerdict judge_completion(const PublicationBundle& bundle) {
	const auto judged = judge_publication(bundle);
	if (judged.complete) return {true, {}, {}};
	std::string message;
	for (const auto& gap : judged.gaps) message += (message.empty() ? "" : "、") + gap.message;
	const bool waits = judged.next == NextStep::repoll || judged.next == NextStep::waiting_publication;
	return {false, waits ? GateVerdict::Next::wait : GateVerdict::Next::blocked, std::move(message)};
}

Runtime::Runtime(Config config, RuntimeDeps deps)
	: config_(std::move(config)), deps_(with_defaults(std::move(deps))), store_(std::make_unique<SqliteLedgerStore>(open_db(config_))),
	  vault_(std::make_unique<NoDelegation>()), cards_("ana cards", kCardsEvery, [this] { sync_cards(); }, deps_.log, true),
	  driver_("ana engine", kDriveEvery, [this] { tick(); }, deps_.log, true), refresher_("ana catalogs", kRefreshEvery, [this] {
		  for (const auto& [service, extra] : extras_) refresh(service);
	  }, deps_.log, true),
	  lane_(2, 16) {
	Policy policy;
	policy.tenant = config_.tenant;
	engine_ = std::make_unique<Engine>(EngineDeps{*store_, services_, *vault_,
		[this](const std::string& person, const std::string& role, const std::string& project) { return config_.has_role(person, role, project); }, judge_completion, deps_.now,
		new_id, [this](const Work& work, const std::string& pr) { look_at_publication(work, pr); }, [this] { cards_.trigger(); }, policy});
	add_builtin();
	for (auto& entry : deps_.providers) add(std::move(entry));
	//内蔵の宣言は手元にあるので待たない。wire の相手は refresher_ が聞く
	for (const auto& [service, extra] : extras_) refresh(service);
	add_wire();
	for (const auto& flow : config_.flows) engine_->add_flow(flow);
	if (!config_.workflow_projects.empty()) {
		book_ = std::make_unique<workflows::Book>(workflows::BookDeps{*store_, *engine_, config_.tenant, deps_.now, new_id, config_.workflow_schedules});
		for (const auto& problem : book_->restore()) deps_.log("ana workflow: 動かす版を戻せない: " + problem);
		gates_ = std::make_unique<workflows::Gates>(workflows::GatesDeps{*store_, *engine_, *book_, deps_.now,
			[this](const std::string& person, const std::string& role, const std::string& project) { return config_.has_role(person, role, project); }, config_.gates});
	}
}

Runtime::~Runtime() { stop(); }

void Runtime::add(ProviderEntry entry, std::string note) {
	extras_[entry.service] = {entry.projects, std::move(note)};
	services_.add(std::move(entry));
}

void Runtime::add_builtin() {
	if (!config_.revisor_projects.empty()) {
		if (!deps_.revisor_base_url) throw std::runtime_error("ana: Revisor の場所を引く口が無い");
		RevisorProviderOptions options;
		options.target_of = [this](const std::string& work) { return remote_of(work); };
		options.source = {deps_.revisor_base_url, deps_.revisor_fetch};
		options.git.store_dir = config_.db_path + ".remotes";
		options.git.now = deps_.now;
		options.on_evidence = [this](const std::string& work, const Json& part) {
			if (const auto refused = engine_->add_evidence(work, part)) throw std::runtime_error("ana evidence: " + refused->text());
		};
		options.on_record = [this](const std::string& id, const Json& record) {
			store_->transact([&](LedgerTx& tx) { tx.save("evidence-record", id, record, {}); });
		};
		options.now = deps_.now;
		revisor_ = std::make_shared<RevisorProvider>(std::move(options));
		add({"revisor", revisor_, {"review.evidence.read", "publication.state.read", "publication.main.verify"},
			config_.revisor_projects, false});
	}
	if (!config_.nexus_projects.empty()) {
		if (deps_.tasks == nullptr) throw std::runtime_error("ana: 提供者 nexus にはタスク台帳が要る (CONCORDIA_FEDERATION_LISTEN=1)");
		AgentRunsDeps options;
		options.ledger = deps_.tasks;
		options.observations = deps_.observations;
		//依頼の本文を置く場所が決まるまで、どの依頼も受けない
		options.brief = [](const std::string&, const std::string&, const std::string&) { return std::optional<std::string>(); };
		options.now = deps_.now;
		options.new_id = new_id;
		agents_ = std::make_shared<AgentRuns>(open_db(config_), std::move(options));
		add({std::string(kAgentService), agents_, {std::string(kAgentTaskRun)}, config_.nexus_projects, false}, "書込の承認を確かめる方法が決まるまで、依頼を受けない");
	}
	if (!config_.job_projects.empty()) add_jobs();
	if (!config_.task_projects.empty()) add_tasks();
}

std::string Runtime::owner_of(const std::string& written, const char* provider) const {
	if (!deps_.owner.empty() && !written.empty() && deps_.owner != written) throw std::runtime_error(std::string("ana: providers.") + provider + ".owner が、この Cc の持ち主と違う");
	return deps_.owner.empty() ? written : deps_.owner;
}

bool Runtime::started_by(const std::string& id, const std::string& owner) {
	std::optional<Run> run;
	read([&](LedgerTx& tx) { run = ledger::run(tx, id); });
	return run && !owner.empty() && run->requester == owner;
}

std::optional<session_runs::WorkflowAttempt> Runtime::place_of(const std::string& id) {
	std::optional<session_runs::WorkflowAttempt> place;
	read([&](LedgerTx& tx) {
		const auto kick = ledger::kick(tx, id);
		if (!kick) return;
		//同じ工程の中のやり直しも、戻ってきた分も、出した順に 1 つずつ数える
		std::int64_t number = 0;
		for (const auto& each : ledger::kicks_of_run(tx, kick->run)) {
			if (each.state != kick->state) continue;
			++number;
			if (each.id == id) break;
		}
		place = {kick->run, kick->state, number};
	});
	return place;
}

std::optional<std::string> Runtime::text_of(const std::string& id, const std::string& hash) {
	std::optional<std::string> text;
	read([&](LedgerTx& tx) {
		const auto kick = ledger::kick(tx, id);
		const auto run = kick ? ledger::run(tx, kick->run) : std::nullopt;
		const auto raw = run ? ledger::flow_json(tx, run->flow_digest) : std::nullopt;
		const auto flow = raw ? parse_flow(*raw) : std::unexpected(ContractError{});
		if (!flow) return;
		if (const auto found = flow->texts.find(hash); found != flow->texts.end()) text = found->second;
	});
	return text;
}

void Runtime::add_jobs() {
	if (deps_.jobs == nullptr) throw std::runtime_error("ana: 提供者 sessionRuns には実行の台帳が要る (CONCORDIA_SESSION_RUNS=1)");
	const auto owner = owner_of(config_.job_owner, "sessionRuns");
	if (config_.unattended_jobs && owner.empty()) throw std::runtime_error("ana: 登録した仕事を起動するには、持ち主が要る (providers.sessionRuns.owner)");
	JobRunsDeps options;
	options.ledger = deps_.jobs;
	options.owner_started = [this, owner](const std::string& run) { return started_by(run, owner); };
	options.place_of = [this](const std::string& kick) { return place_of(kick); };
	options.text_of = [this](const std::string& kick, const std::string& hash) { return text_of(kick, hash); };
	options.now = deps_.now;
	options.new_id = new_id;
	jobs_ = std::make_shared<JobRuns>(open_db(config_), std::move(options));
	add({std::string(kJobService), jobs_, {std::string(kJobStart)}, config_.job_projects, false, config_.unattended_jobs},
		config_.unattended_jobs ? "" : "仕事の起動は、設定で開いていない (providers.sessionRuns.unattended)");
}

void Runtime::add_tasks() {
	if (deps_.tasks == nullptr) throw std::runtime_error("ana: 提供者 agentTasks には、Nexus がつなぐ口が要る (CONCORDIA_FEDERATION_LISTEN=1)");
	const auto owner = owner_of(config_.task_owner, "agentTasks");
	if (config_.unattended_tasks && owner.empty()) throw std::runtime_error("ana: 外のエージェントに頼むには、持ち主が要る (providers.agentTasks.owner)");
	AgentTasksDeps options;
	options.ledger = deps_.tasks;
	options.rules = config_.task_rules;
	options.owner_started = [this, owner](const std::string& run) { return started_by(run, owner); };
	options.place_of = [this](const std::string& kick) { return place_of(kick); };
	options.text_of = [this](const std::string& kick, const std::string& hash) { return text_of(kick, hash); };
	options.now = deps_.now;
	options.new_id = new_id;
	tasks_ = std::make_shared<AgentTasks>(open_db(config_), std::move(options));
	add({std::string(kTaskService), tasks_, {std::string(kTaskRequest)}, config_.task_projects, false, config_.unattended_tasks},
		config_.unattended_tasks ? "" : "外のエージェントへの頼みは、設定で開いていない (providers.agentTasks.unattended)");
}

void Runtime::add_wire() {
	if (!config_.wire) return;
	for (const auto& peer : config_.wire->peers) {
		wire::TlsClientOptions options;
		options.host = peer.host;
		options.port = peer.port;
		options.identity = config_.wire->identity;
		options.peer_keys = peer.keys;
		options.registry = config_.wire->registry;
		auto client = wire::TlsClient::create(std::move(options));
		if (!client) throw std::runtime_error("ana wire: " + peer.service + ": " + client.error().text());
		std::shared_ptr<wire::TlsClient> link = std::move(*client);
		links_.push_back(link);
		add({peer.service, std::make_shared<wire::WireProvider>(wire::WireProviderOptions{config_.wire->registry, {}, std::chrono::milliseconds(10000), peer.durable_ledger}, link),
				peer.subjects, peer.projects, false},
			kNoIssuer);
	}
}

void Runtime::take_over() { engine_->begin(new_id("cc")); }

Json Runtime::control() {
	if (!deps_.control) return control_view::board(nullptr, nullptr, deps_.now());
	return deps_.control([this](const std::string& id) {
		bool ended = false;
		read([&](LedgerTx& tx) {
			const auto run = ledger::run(tx, id);
			ended = run && is_terminal(run->status);
		});
		return ended;
	});
}

void Runtime::start() {
	take_over();
	if (config_.wire && config_.wire->listen) {
		wire::TlsServerOptions options;
		options.address = config_.wire->listen->address;
		options.port = config_.wire->listen->port;
		options.identity = config_.wire->identity;
		options.registry = config_.wire->registry;
		options.log = deps_.log;
		for (const auto& peer : config_.wire->peers) {
			for (const auto& key : peer.keys) options.peers.emplace(key, peer.service);
		}
		//資格を検証する口が無い間は、鍵の合う相手でも通さない
		const auto nobody = [](const wire::Credentials&) { return std::optional<wire::VerifiedCaller>(); };
		auto server = wire::TlsServer::start(std::move(options), nobody,
			{{Operation::report_event, wire::report_event_handler(config_.wire->registry.contract_version, [this](const auto& caller, const auto& event) { return receive(caller, event); })}});
		if (!server) throw std::runtime_error("ana wire: " + server.error().text());
		server_ = std::move(*server);
	}
	cards_.start();
	refresher_.start();
	driver_.start();
}

void Runtime::stop() {
	stopping_ = true;
	lane_.stop();
	if (server_) server_->stop();
	//待っている通信を先に切って、進める糸が早く戻るようにする
	for (const auto& link : links_) link->stop();
	driver_.stop();
	refresher_.stop();
	cards_.stop();
}

void Runtime::refresh(const std::string& service) {
	const auto& projects = extras_.at(service).projects;
	const auto named = std::ranges::find_if(projects, [](const auto& project) { return project != "*"; });
	services_.refresh(service, {config_.tenant, named == projects.end() ? "concordia" : *named, new_id("chain"), new_id("call"), std::nullopt});
	//採用できなかった理由は登録簿が覚え、画面に出す
}

void Runtime::look_at_publication(const Work& work, const std::string& pr) {
	if (!revisor_) return;
	PublicationBundle bundle;
	read([&](LedgerTx& tx) { bundle = ledger::evidence(tx, work); });
	if (bundle.review) revisor_->look(work.id, pr, bundle.review->review_revision);
}

std::optional<RegisteredRemote> Runtime::remote_of(const std::string& work_id) {
	std::optional<Work> work;
	read([&](LedgerTx& tx) { work = ledger::work(tx, work_id); });
	if (!work || !work->publication) return std::nullopt;
	const auto* target = config_.target(work->project, work->publication->target_id);
	//仕事に固定した後で設定の対象が変わっていれば、別の所を読みに行かない
	if (target == nullptr || target->remote.target != *work->publication) return std::nullopt;
	return target->remote;
}

CallResult<ReportEventReply> Runtime::receive(const wire::VerifiedCaller& caller, const ReportEventRequest& event) {
	auto reply = engine_->report_event(caller.service, event);
	if (!reply) return std::unexpected(CallFailure{CallFailure::Kind::refused, reply.error(), false, {}, {}});
	wake();
	return Replied<ReportEventReply>{std::move(*reply), "complete", {}};
}

std::vector<ServiceStatus> Runtime::services() const {
	std::vector<ServiceStatus> out;
	for (auto& view : services_.services()) {
		const auto& extra = extras_.at(view.service);
		const bool registered = services_.registered_writes(view.service);
		const bool writes = registered || services_.approved_writes(view.service);
		out.push_back({std::move(view), extra.projects, writes, registered, extra.note});
	}
	return out;
}

std::optional<AgentRunView> Runtime::agent_run(const std::string& execution) { return agents_ ? agents_->view(execution) : std::nullopt; }

std::expected<ActioBasis, BasisFailure> Runtime::basis(const TaskRef& ref) const {
	if (!deps_.basis) return std::unexpected(BasisFailure{BasisFailureKind::unavailable, "Actio を読む口が無い"});
	return deps_.basis(ref);
}

void Runtime::tick() {
	if (agents_) agents_->sync();
	if (book_) book_->tick();
	for (int i = 0; i < kMaxRounds && !stopping_ && engine_->drive(); ++i) {}
}

void Runtime::sync_cards() {
	if (deps_.cards == nullptr) return;
	std::vector<control_cards::CardSourceItem> items;
	read([&](LedgerTx& tx) { items = card_items(tx, {[this](const Pin& pin) { return services_.action(pin); }, deps_.web_base, now()}); });
	if (std::ranges::equal(items, shown_, same_item) && now() - shown_at_ < kCardsEvery.count()) return;
	for (const char* kind : {kDecisionCards, kAttentionCards}) {
		std::vector<control_cards::CardSourceItem> own;
		std::ranges::copy_if(items, std::back_inserter(own), [kind](const auto& item) { return item.source_kind == kind; });
		control_cards::sync_source_cards(*deps_.cards, kind, own, shared::random_uuid, now());
	}
	shown_ = std::move(items);
	shown_at_ = now();
}

} // namespace concordia::ana::surface
