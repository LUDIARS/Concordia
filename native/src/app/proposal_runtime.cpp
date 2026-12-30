// Domain: runtime-orchestration
#include "app/proposal_runtime.hpp"

#include "control_cards/reminder.hpp"
#include "federation/task_json.hpp"
#include "projects/resolver.hpp"
#include "proposals/cards.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kTickEvery{60000};
constexpr const char* kExpireDaysKey = "admin.launch_proposals_expire_days";
constexpr const char* kDigestHourKey = "admin.launch_proposals_morning_digest_hour";
constexpr const char* kLastSentKey = "launch_proposals.morning_digest_last_sent_date";

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	proposals::ensure_schema(db);
	return db;
}

} // namespace

ProposalRuntime::ProposalRuntime(ProposalRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), proposals::integer_columns()),
	  service_(store_, {shared::now_ms, shared::random_uuid}, [this] {
		  proposals::ServicePorts ports;
		  if (deps_.ledger) {
			  ports.submit = [ledger = deps_.ledger](const federation::SubmitTaskInput& input) { return ledger->submit(input).task_id; };
			  ports.find_task = [ledger = deps_.ledger](const std::string& origin) -> std::optional<std::string> {
				  const auto task = ledger->find(origin);
				  return task ? std::optional(task->task_id) : std::nullopt;
			  };
		  }
		  ports.card_id = [cards = deps_.cards](const std::string& kind, const std::string& source_key) -> std::optional<std::string> {
			  const auto card = cards ? cards->find_by_source(proposals::card_source(kind), source_key) : std::nullopt;
			  return card ? std::optional(card->id) : std::nullopt;
		  };
		  ports.data_class = [this](const std::string& source_key) { return delegations_ ? delegations_->data_class(source_key) : std::nullopt; };
		  ports.project_code = [this](const std::string& name) { return project_code(name); };
		  ports.expire_days = [this] { return proposals::expire_days(setting(kExpireDaysKey)); };
		  ports.changed = [this] {
			  if (delegation_sync_) delegation_sync_->trigger();
			  sync_cards();
		  };
		  return ports;
	  }()),
	  device_keys_(store_, {shared::now_ms, shared::random_uuid}, [this](const std::string& text) {
		  if (deps_.log) deps_.log(text);
		  if (deps_.post_control) deps_.post_control(text);
	  }),
	  once_(service_) {
	if (!deps_.enabled) return;
	if (deps_.post_control && deps_.config && deps_.config->can_encrypt()) {
		proposals::DigestPorts ports;
		ports.hour = [this] { return proposals::digest_hour(setting(kDigestHourKey)); };
		ports.last_sent = [this] { return setting(kLastSentKey); };
		ports.save_sent = [this](const std::string& date) {
			deps_.config->transaction([&](settings::ConfigOps& ops) { ops.set(settings::SettingStore::Meta, kLastSentKey, date); });
		};
		ports.post = deps_.post_control;
		ports.is_quiet = control_cards::is_quiet_hours_local;
		ports.control_url = deps_.control_url;
		ports.log = deps_.log;
		digest_ = std::make_unique<proposals::MorningDigest>(store_, std::move(ports));
	}
	tick_ = std::make_unique<shared::Periodic>("launch proposals", kTickEvery, [this] { tick(); }, deps_.log, true);
	if (deps_.service_delegations) open_delegations();
}

void ProposalRuntime::open_delegations() {
	if (!deps_.ledger) throw std::runtime_error("service delegations need the federation task ledger (CONCORDIA_FEDERATION_LISTEN=1)");
	auto db = deps_.open_db();
	delegation::ensure_schema(db);
	delegation::DeskPorts ports;
	ports.now_ms = shared::now_ms;
	ports.propose = [this](const proposals::Draft& draft) { return service_.create(draft); };
	ports.proposal = [this](const std::string& id) { return proposals::find_proposal(store_, id); };
	ports.withdraw_proposal = [this](const std::string& id, const std::string& reason) { return service_.withdraw(id, reason); };
	//サービスは code か登録した名前で書く。画面の文のように、文の中から拾うことはしない
	ports.project_code = [projects = deps_.projects](const std::string& name) -> std::optional<std::string> {
		if (!projects) return std::nullopt;
		if (const auto row = projects->find_by_code(name)) return row->code;
		for (const auto& row : projects->list()) {
			if (row.project == name) return row.code;
		}
		return std::nullopt;
	};
	ports.task = [ledger = deps_.ledger](const std::string& origin) { return ledger->find(origin); };
	ports.withdraw_task = [ledger = deps_.ledger](const std::string& id) { return ledger->withdraw(id); };
	ports.changed = [this](const delegation::Delegation& changed) {
		if (delegation_changed_) delegation_changed_(changed);
	};
	delegations_ = std::make_unique<delegation::Desk>(std::move(db), std::move(ports));
	delegation_sync_ = std::make_shared<shared::Periodic>("service delegations", kTickEvery, [this] { delegations_->sync(); }, deps_.log, true);
	deps_.ledger->observe_changes([sync = delegation_sync_](const std::string&) { sync->trigger(); });
}

std::optional<std::string> ProposalRuntime::project_code(const std::string& name) const {
	if (!deps_.projects) return std::nullopt;
	if (const auto row = deps_.projects->find_by_code(name)) return row->code;
	const auto target = projects::ProjectResolver(deps_.projects->list()).target_from_text(name);
	return target ? std::optional(target->code) : std::nullopt;
}

std::optional<std::string> ProposalRuntime::setting(const std::string& key) const {
	return deps_.config ? deps_.config->snapshot().get(settings::SettingStore::Meta, key) : std::nullopt;
}

void ProposalRuntime::sync_cards() {
	if (!deps_.cards || !deps_.enabled) return;
	const std::lock_guard lock(cards_mutex_);
	proposals::sync_cards(*deps_.cards, store_, shared::random_uuid, shared::now_ms(), deps_.control_url);
}

void ProposalRuntime::tick() {
	service_.expire();
	if (deps_.ledger) service_.recover();
	sync_cards();
	if (digest_) digest_->tick(shared::now_ms());
}

http::OwnerTaskCreated ProposalRuntime::create_task(const http::OwnerTask& task) const {
	const auto scope = actio::BindingScope::repo_path(task.repo_path);
	std::vector<actio::Binding> matches;
	for (const auto& binding : deps_.actio->binding_reader()(scope)) {
		if (actio::matches_scope(binding.project, binding.repo_path, scope) && !binding.subsidiary_id) matches.push_back(binding);
	}
	if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
	actio::CreateInput input;
	input.source_ref = task.source_ref;
	input.title = task.title;
	input.body = task.body;
	input.kind = task.kind;
	input.due_at = task.due_at;
	actio::WorkflowClient client(deps_.actio->request(), deps_.log);
	const auto created = client.create(matches.front(), input).task;
	const auto id = org::text_of(created, "id");
	if (!id) throw std::runtime_error("Actio task create answered without an id");
	return {"actio:" + *id, matches.front().repo_path, actio::workflow_status(org::text_of(created, "status").value_or(""))};
}

http::ProposalRouteDeps ProposalRuntime::routes() { return {deps_.enabled, &service_, &device_keys_}; }

http::OwnerEntryRouteDeps ProposalRuntime::owner_entry() {
	http::OwnerEntryRouteDeps out;
	out.write_enabled = deps_.enabled;
	out.widget_token = deps_.widget_token;
	out.remote_token = deps_.remote_token;
	out.service = &service_;
	out.device_keys = &device_keys_;
	out.once = &once_;
	out.projects = deps_.projects;
	if (deps_.actio) out.create_task = [this](const http::OwnerTask& task) { return create_task(task); };
	if (deps_.ledger) {
		out.federation_task = [ledger = deps_.ledger](const std::string& task_id) -> std::optional<lapilli::json::Json> {
			const auto task = ledger->get(task_id);
			return task ? std::optional(federation::task_view_json(*task)) : std::nullopt;
		};
	}
	return out;
}

std::string ProposalRuntime::describe() const {
	return std::string("launch proposals on (runs go to ") + (deps_.ledger ? "the federation task ledger" : "nobody: no task ledger, runs fail") +
		(digest_ ? "; morning digest to the Discord control channel)" : "; no morning digest: needs Discord and the settings key)");
}

void ProposalRuntime::start() {
	if (tick_) tick_->start();
	if (delegation_sync_) delegation_sync_->start();
}

void ProposalRuntime::stop() {
	if (tick_) tick_->stop();
	if (delegation_sync_) delegation_sync_->stop();
}

} // namespace concordia::app
