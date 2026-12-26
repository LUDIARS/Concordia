// Domain: runtime-orchestration
#include "app/bounty_runtime.hpp"

#include "notify/discord_config.hpp"
#include "shared/iso_time.hpp"
#include "shared/repo_origin.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kTickEvery{120000};
constexpr const char* kLimitKey = "bounty.hotfix_daily_limit";
constexpr const char* kCocoiruKey = "bounty.cocoiru_operator_key_enc";

bool is_active(const nexus::SessionView& session) {
	const auto status = session.monitor_status();
	return status != "ended" && status != "lost" && status != "abandoned";
}

} // namespace

BountyRuntime::BountyRuntime(BountyRuntimeDeps deps, std::optional<BountyDiscordDeps> discord) : deps_(std::move(deps)), discord_(std::move(discord)) {
	auto db = deps_.open_db();
	bounty::ensure_schema(db);
	deps_.actio.repo_path = [projects = deps_.projects](const std::string& code) -> std::optional<std::string> {
		const auto row = projects ? projects->find_by_code(code) : std::nullopt;
		return row ? std::optional(row->repo_path) : std::nullopt;
	};
	bounty_ = std::make_unique<bounty::Bounty>(std::move(db), org::Clock{shared::now_ms, shared::random_uuid}, intake_ports(), flow_ports());
	if (deps_.enabled) tick_ = std::make_unique<shared::Periodic>("bug bounty", kTickEvery, [this] { bounty_->tick(); }, deps_.log, true);
}

std::vector<bounty::Project> BountyRuntime::registered() const {
	std::vector<bounty::Project> out;
	if (!deps_.projects) return out;
	for (const auto& row : deps_.projects->list()) out.push_back({row.code, row.project});
	return out;
}

std::optional<std::string> BountyRuntime::setting(settings::SettingStore store, const std::string& key) const {
	return deps_.config ? deps_.config->snapshot().get(store, key) : std::nullopt;
}

//走行を名乗る ID の確かめと PR の番号にだけ使い、中身は外へ出さないので、持ち主によらず見る
std::vector<nexus::SessionView> BountyRuntime::sessions() const {
	if (!deps_.observations) return {};
	return nexus::visible_sessions(*deps_.observations, deps_.site_owners, hub::Viewer{std::nullopt, true}, shared::now_ms());
}

bounty::IntakePorts BountyRuntime::intake_ports() const {
	bounty::IntakePorts ports;
	ports.projects = [this] { return registered(); };
	ports.company_projects = [store = deps_.org_store](const std::string& id) -> std::optional<std::vector<std::string>> {
		if (!store || !org::find_subsidiary(*store, id)) return std::nullopt;
		return org::subsidiary_projects(*store, id);
	};
	//Cc はセッションを持たないので、Nexus の観測で動いていると分かる物だけを認める。会社と依頼者は観測に無い
	ports.session = [this](const std::string& id) -> std::optional<bounty::Session> {
		for (const auto& session : sessions()) {
			if (session.observation.native_session_id == id) return bounty::Session{id, is_active(session), std::nullopt, std::nullopt};
		}
		return std::nullopt;
	};
	return ports;
}

bounty::FlowPorts BountyRuntime::flow_ports() {
	bounty::FlowPorts ports;
	ports.launch = [this](const std::string& run_id, const std::string& project, const std::string& brief) {
		if (!deps_.ledger) throw std::runtime_error("the federation task ledger is not available");
		federation::SubmitTaskInput input;
		input.project = project;
		input.provider = "claude";
		input.untrusted_input = true;	//報告者の書いた文を含むので、組織の専用ランナーだけが受け取る
		input.brief = brief;
		const auto task_id = deps_.ledger->submit(input).task_id;
		const std::lock_guard lock(runs_mutex_);
		runs_[run_id] = task_id;
	};
	ports.run = [this](const std::string& run_id) { return find_run(run_id); };
	const auto* projects = deps_.projects;
	ports.is_registered = [projects](const std::string& code) { return projects && projects->find_by_code(code).has_value(); };
	ports.revisor_workflow = [projects](const std::string& code) -> std::optional<std::string> {
		const auto row = projects ? projects->find_by_code(code) : std::nullopt;
		return row ? row->revisor_workflow : std::nullopt;
	};
	ports.hotfix_daily_limit = [this] { return bounty::hotfix_daily_limit(setting(settings::SettingStore::Meta, kLimitKey)); };
	ports.create_task = [this](const Json& report, const std::string& title, const std::string& description) {
		return bounty::create_actio_task(deps_.actio, report, title, description);
	};
	ports.task_status = [this](const Json& report) { return bounty::actio_task_status(deps_.actio, report); };
	ports.pull_request_of_task = [this](const Json& report) { return pull_request_of_task(report); };
	ports.reply = [this](const Json& report, const std::string& message) { return reply(report, message); };
	ports.notify_authority = [this](const std::string& message) {
		const auto channel = setting(settings::SettingStore::Discord, bounty::kAuthorityChannelKey).value_or("");
		if ((channel.empty() || !post(channel, std::nullopt, message, std::nullopt)) && deps_.log) deps_.log("bounty authority notice was not delivered");
	};
	ports.log = deps_.log;
	return ports;
}

std::optional<bounty::Run> BountyRuntime::find_run(const std::string& run_id) {
	using federation::AssignmentState;
	std::string task_id;
	{
		const std::lock_guard lock(runs_mutex_);
		const auto it = runs_.find(run_id);
		if (it == runs_.end()) return std::nullopt;
		task_id = it->second;
	}
	const auto task = deps_.ledger ? deps_.ledger->get(task_id) : std::nullopt;
	if (!task) return std::nullopt;
	bounty::Run run;
	run.runner_id = task->runner_id.value_or("federation:" + task_id);
	if (task->state == AssignmentState::Queued || task->state == AssignmentState::Leased) return run;
	run.state = task->state == AssignmentState::Done ? bounty::Run::State::done : bounty::Run::State::failed;
	if (task->result) {
		run.summary = task->result->summary;
		run.result_url = task->result->result_url.value_or("");
	}
	return run;
}

//Actio のタスクを名乗っている走行の PR。PR の記録にあればそれ、無ければ観測の PR の URL
std::optional<std::string> BountyRuntime::pull_request_of_task(const Json& report) const {
	const auto task = org::text_of(report, "actio_task_ref").value_or("");
	const auto project = deps_.projects ? deps_.projects->find_by_code(org::text_of(report, "project_code").value_or("")) : std::nullopt;
	if (!project || !project->repo_origin) return std::nullopt;
	const auto origin = lapilli::text::ascii_lower(shared::normalize_repo_origin(*project->repo_origin));
	for (const auto& session : sessions()) {
		const auto& seen = session.observation;
		if (std::find(seen.task_keys.begin(), seen.task_keys.end(), task) == seen.task_keys.end()) continue;
		if (deps_.pull_requests) {
			pr::ListOptions options;
			options.author_session_id = seen.native_session_id;
			options.limit = 50;
			for (const auto& row : deps_.pull_requests->list(options)) {
				if (lapilli::text::ascii_lower(shared::normalize_repo_origin(row.repo_origin)) == origin) return std::to_string(row.number);
			}
		}
		//同じプロジェクトの走行だけ。別のリポジトリの PR を取り違えない
		if (seen.pr_url && seen.project_key == project->code) return bounty::pull_request_number(*seen.pr_url);
	}
	return std::nullopt;
}

bool BountyRuntime::post(const std::string& channel_id, const std::optional<std::string>& company_id, const std::string& text, const std::optional<std::string>& mention) const {
	if (!discord_) return false;
	//子会社の報告は子会社の Bot で返す。Bot が無ければ本社の Bot
	const auto company = company_id && deps_.org_store ? org::find_subsidiary(*deps_.org_store, *company_id) : std::nullopt;
	const auto encrypted = company ? org::text_of(*company, "bot_token_enc") : std::nullopt;
	const auto token = encrypted && deps_.box && discord_->rest_for_token ? deps_.box->decrypt(*encrypted) : std::nullopt;
	const auto sent = token ? discord_->rest_for_token(*token).send_message(channel_id, text, mention) : discord_->rest->send_message(channel_id, text, mention);
	if (!sent.ok && deps_.log) deps_.log("bounty post failed: " + sent.error);
	return sent.ok;
}

//セッションと Cocoiru へは押し込む口が無いので返さない (報告は GET /v1/bounty/reports/:id で読める)
bool BountyRuntime::reply(const Json& report, const std::string& message) {
	if (report.at("intake_platform") != "discord") return false;
	const auto ref = lapilli::json::try_parse(report.at("intake_ref_json").get<std::string>()).value_or(Json(nullptr));
	const auto channel = org::text_of(ref, "channel_id").value_or("");
	if (!notify::is_snowflake(channel)) return false;
	const auto id = org::text_of(report, "reporter_id");
	const auto reporter = id ? bounty_->store.reporter(*id) : std::nullopt;
	const auto user = reporter && reporter->at("platform") == "discord" ? org::text_of(*reporter, "platform_user_id") : std::nullopt;
	return post(channel, org::text_of(report, "subsidiary_id"), message, user && notify::is_snowflake(*user) ? user : std::nullopt);
}

//TS 版は鍵を暗号化してから、表の側でもう一度暗号化して置く
std::optional<std::string> BountyRuntime::cocoiru_key() const {
	auto value = setting(settings::SettingStore::Meta, kCocoiruKey);
	if (value && shared::is_encrypted(*value)) value = deps_.box ? deps_.box->decrypt(*value) : std::nullopt;
	return value && !lapilli::text::js_trim(*value).empty() ? value : std::nullopt;
}

void BountyRuntime::set_cocoiru_key(const std::optional<std::string>& key) const {
	if (!deps_.config || (key && !deps_.box)) throw bounty::BountyError("secret_box_unavailable");
	deps_.config->transaction([&](settings::ConfigOps& ops) {
		if (key) ops.set(settings::SettingStore::Meta, kCocoiruKey, deps_.box->encrypt(*key));
		else ops.remove(settings::SettingStore::Meta, kCocoiruKey);
	});
}

http::BountyRouteDeps BountyRuntime::routes() {
	http::BountyRouteDeps out;
	out.bounty = bounty_.get();
	out.write_enabled = deps_.enabled;
	out.public_projects = [projects = deps_.projects] {
		std::vector<bounty::Project> rows;
		if (!projects) return rows;
		for (const auto& row : projects->list()) {
			if (row.public_issues) rows.push_back({row.code, row.project});
		}
		return rows;
	};
	out.hotfix_daily_limit = [this] { return bounty::hotfix_daily_limit(setting(settings::SettingStore::Meta, kLimitKey)); };
	out.cocoiru_key = [this] { return cocoiru_key(); };
	out.set_cocoiru_key = [this](const std::optional<std::string>& key) { set_cocoiru_key(key); };
	return out;
}

std::string BountyRuntime::resolved_section(const std::string& project, const std::string& code, const std::string& hash, const std::vector<std::string>& pull_requests) {
	return deps_.enabled ? bounty::resolved_section(bounty_->close.on_deployed(project, code, hash, pull_requests)) : "";
}

std::optional<bounty::DiscordDeps> BountyRuntime::discord_deps() {
	if (!deps_.enabled || !discord_) return std::nullopt;
	bounty::DiscordDeps out;
	out.bounty = bounty_.get();
	out.guild_id = discord_->guild_id;
	out.projects = [this] { return registered(); };
	out.is_authority = discord_->is_authority;
	out.responder = notify::rest_component_responder(*discord_->rest);
	out.announce = [this](const std::string& channel, const std::string& text) { return post(channel, std::nullopt, text, std::nullopt); };
	out.log = deps_.log;
	return out;
}

std::string BountyRuntime::describe() const {
	return std::string("bug bounty on (triage and hotfix go to ") + (deps_.ledger ? "the federation task ledger" : "nobody: no task ledger, reports wait for an authority") +
		(discord_ ? "; /bug in Discord)" : ")");
}

//権限者への知らせの置き場。作れなくても受付は動かす
void BountyRuntime::prepare_channel() {
	try {
		auto db = deps_.open_db();
		notify::ensure_discord_config_schema(db);
		notify::DiscordConfigRepository config(std::move(db));
		const bounty::ChannelMemory memory{[this](const std::string& key) { return setting(settings::SettingStore::Discord, key); },
			[&](const std::string& key, const std::string& value) { config.set(key, value); }};
		bounty::ensure_report_channel(teams::Guild(discord_->rest, discord_->guild_id), memory);
	} catch (const std::exception& error) {
		if (deps_.log) deps_.log(std::string("bounty report channel unavailable: ") + error.what());
	}
}

void BountyRuntime::start() {
	if (!tick_) return;
	if (discord_) prepare_channel();
	tick_->start();
}

void BountyRuntime::stop() {
	if (tick_) tick_->stop();
}

} // namespace concordia::app
