// Domain: runtime-orchestration
#include "app/daily_goal_runtime.hpp"

#include "notify/discord_config.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::app {

namespace {

using std::chrono::milliseconds;

constexpr milliseconds kTickEvery{60'000};
constexpr milliseconds kFirstTick{5'000};
constexpr milliseconds kDeliverEvery{5'000};
constexpr milliseconds kAskEvery{1'000};
constexpr std::size_t kLaneLimit = 64;
constexpr std::int64_t kPrLimit = 100;
constexpr const char* kChannelKey = "daily_goal_channel_id";

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	daily_goals::ensure_schema(db);
	return db;
}

std::vector<daily_goals::EvidencePr> evidence_prs(const std::vector<pr::PrRecord>& rows) {
	std::vector<daily_goals::EvidencePr> out;
	for (const auto& row : rows) out.push_back({row.repo_origin, row.number, row.state, row.review_state, row.updated_at, row.title});
	return out;
}

bool is_task_id(const std::string& id) {
	return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-'; });
}

} // namespace

DailyGoalRuntime::DailyGoalRuntime(DailyGoalRuntimeDeps deps, std::optional<DailyGoalDiscordDeps> discord)
	: deps_(std::move(deps)), discord_(std::move(discord)), store_(prepared(deps_.open_db()), daily_goals::integer_columns()),
	  service_(store_, {shared::now_ms, shared::random_uuid}, ports()) {
	if (!deps_.enabled) return;
	tick_ = std::make_unique<shared::Periodic>("daily goals", kTickEvery, kFirstTick, [this] {
		if (workflow_on()) service_.tick(shared::now_ms());
	}, deps_.log);
	answers_ = std::make_unique<shared::Periodic>("daily goal answers", kAskEvery, [this] {
		service_.advance_checkpoints();
		if (surface_ && surface_->waiting()) lane_->post([this] { surface_->advance(); });
	}, deps_.log);
	if (!discord_) return;
	places_ = std::make_unique<chat_relay::ChannelPlaces>(discord_->guild_id);
	lane_ = std::make_unique<http::SlowLane>(1, kLaneLimit);
	delivery_ = std::make_unique<shared::Periodic>("daily goal cards", kDeliverEvery, [this] { surface_->deliver(); }, deps_.log, true);
	daily_goals::DiscordDeps surface;
	surface.rest = discord_->rest;
	surface.guild_id = discord_->guild_id;
	surface.service = &service_;
	surface.saved_channel = [this] { return setting(settings::SettingStore::Discord, kChannelKey); };
	surface.save_channel = [this](const std::string& channel_id) { save_channel(channel_id); };
	surface.role_of = [staff = deps_.staff](const std::string& user_id) { return staff ? staff->role_of(staff::Platform::discord, user_id) : std::nullopt; };
	surface.enabled = [this] { return workflow_on(); };
	surface.now_ms = shared::now_ms;
	surface.deliver_soon = [this] { delivery_->trigger(); };
	surface.log = deps_.log;
	surface_ = std::make_unique<daily_goals::DiscordSurface>(std::move(surface));
}

std::optional<std::string> DailyGoalRuntime::setting(settings::SettingStore store, const std::string& key) const {
	return deps_.config ? deps_.config->snapshot().get(store, key) : std::nullopt;
}

bool DailyGoalRuntime::workflow_on() const {
	if (!deps_.config || !deps_.env) return true;
	const auto stored = deps_.config->snapshot();
	return admin::AdminSettings(stored, *deps_.env).workflow("daily_goal").enabled;
}

//覚える所は TS 版と同じ discord_config。値は平文で置く (ほかの Discord の台帳と同じ)
void DailyGoalRuntime::save_channel(const std::string& channel_id) const {
	auto db = deps_.open_db();
	notify::ensure_discord_config_schema(db);
	notify::DiscordConfigRepository(std::move(db)).set(kChannelKey, channel_id);
}

//コードは完全一致、名前は大小を無視。複数のプロジェクトに当たれば採らない
std::optional<daily_goals::ProjectTarget> DailyGoalRuntime::project(const std::string& name) const {
	if (!deps_.projects) return std::nullopt;
	const auto wanted = lapilli::text::js_trim(name);
	if (const auto row = deps_.projects->find_by_code(wanted)) return daily_goals::ProjectTarget{row->project, row->repo_path};
	std::optional<daily_goals::ProjectTarget> found;
	for (const auto& row : deps_.projects->list()) {
		if (!lapilli::text::ascii_iequals(row.project, wanted) && !lapilli::text::ascii_iequals(row.code, wanted)) continue;
		if (found && found->project != row.project) return std::nullopt;
		if (!found) found = daily_goals::ProjectTarget{row.project, row.repo_path};
	}
	return found;
}

std::string DailyGoalRuntime::task_status(const std::string& repo_path, const std::string& task_id) const {
	if (!deps_.actio || !is_task_id(task_id)) throw std::runtime_error("the Actio task cannot be read");
	const auto scope = actio::BindingScope::repo_path(repo_path);
	std::vector<actio::Binding> matches;
	for (const auto& binding : deps_.actio->binding_reader()(scope)) {
		if (actio::matches_scope(binding.project, binding.repo_path, scope)) matches.push_back(binding);
	}
	if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
	const auto task = actio::WorkflowClient(deps_.actio->request(), deps_.log).get(matches.front(), task_id);
	return actio::workflow_status(org::text_of(task, "status").value_or(""));
}

daily_goals::EvidencePorts DailyGoalRuntime::evidence_ports() const {
	daily_goals::EvidencePorts out;
	const auto prs = [records = deps_.pull_requests](const pr::ListOptions& options) {
		if (!records) throw std::runtime_error("no pull request records");
		return evidence_prs(records->list(options));
	};
	out.git = daily_goals::run_git;
	out.repo_origin = [projects = deps_.projects](const std::string& repo_path) -> std::optional<std::string> {
		const auto wanted = projects::normalize_repo_path(repo_path);
		for (const auto& row : projects ? projects->list() : std::vector<projects::ProjectCodeRow>{}) {
			if (projects::normalize_repo_path(row.repo_path) == wanted && !row.repo_origin.value_or("").empty()) return row.repo_origin;
		}
		return std::nullopt;
	};
	out.prs_by_repo = [prs](const std::string& origin) {
		pr::ListOptions options;
		options.repo_origin = origin;
		options.limit = kPrLimit;
		return prs(options);
	};
	out.prs_by_session = [prs](const std::string& session_id) {
		pr::ListOptions options;
		options.author_session_id = session_id;
		options.limit = kPrLimit;
		return prs(options);
	};
	out.local_prs = [list = deps_.revisor.list_local_prs](const std::string& origin) {
		if (!list) throw std::runtime_error("Revisor is not configured");
		std::vector<daily_goals::EvidenceLocalPr> rows;
		for (const auto& row : list()) {
			if (lapilli::text::ascii_iequals(row.repository, origin)) rows.push_back({row.id, row.number, row.status, row.check_status, row.title, row.updated_at});
		}
		return rows;
	};
	out.task_status = [this](const std::string& repo_path, const std::string& task_id) { return task_status(repo_path, task_id); };
	return out;
}

daily_goals::Ports DailyGoalRuntime::ports() {
	daily_goals::Ports out;
	out.extract = [desk = deps_.desk](const std::string& key, const std::string& text) {
		return desk ? daily_goals::extract_goal(*desk, key, text) : daily_goals::ExtractionResult{std::nullopt, "AI の口がありません"};
	};
	out.judge = [desk = deps_.desk](const std::string& key, const daily_goals::JudgeInput& input) {
		return desk ? daily_goals::judge_progress(*desk, key, input) : daily_goals::JudgeResult{std::nullopt, "AI の口がありません"};
	};
	out.journal = daily_goals::memoria_journal(deps_.memoria_url,
		deps_.fetch ? deps_.fetch : [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); });
	out.evidence = [evidence = evidence_ports()](const daily_goals::Goal& goal, std::int64_t since, const daily_goals::GitLog* git) { return daily_goals::collect_evidence(evidence, goal, since, git); };
	out.project = [this](const std::string& name) { return project(name); };
	out.config = [this] { return daily_goals::read_config([this](const std::string& key) { return setting(settings::SettingStore::Meta, key); }); };
	out.log = deps_.log;
	out.delegate = deps_.desk && deps_.desk->delegated() ? deps_.desk : nullptr;
	return out;
}

http::DailyGoalRouteDeps DailyGoalRuntime::routes() {
	return {&service_, [this] { return workflow_on(); }};
}

bool DailyGoalRuntime::on_dispatch(const notify::GatewayDispatch& dispatch) {
	if (!surface_) return false;
	places_->observe(dispatch.type, dispatch.data);
	const bool edited = dispatch.type == "MESSAGE_UPDATE";
	if (!edited && dispatch.type != "MESSAGE_CREATE") return false;
	const auto channel = org::text_of(dispatch.data, "channel_id");
	std::optional<daily_goals::Message> message;
	if (!channel || !surface_->takes(dispatch.data, edited, places_->find(*channel).value_or(std::nullopt), message)) return false;
	if (message && !lane_->post([this, m = std::move(*message)] { surface_->on_message(m); })) deps_.log("daily goal post dropped (busy)");
	return true;
}

bool DailyGoalRuntime::press(const notify::ComponentInteraction& interaction) {
	return surface_ && surface_->press(interaction, notify::rest_component_responder(*discord_->rest));
}

std::string DailyGoalRuntime::describe() const {
	if (service_.delegated()) return "daily goals on (hourly progress checks, deadline summaries to Memoria; reading and judging are delegated to Nexus, and git logs are read by the workers)";
	const auto unavailable = deps_.desk ? deps_.desk->unavailable() : std::optional<std::string>("disabled");
	return std::string("daily goals on (hourly progress checks, deadline summaries to Memoria") +
		(unavailable ? "; AI calls are off, so only structured posts can be registered and progress is not judged)" : ")");
}

void DailyGoalRuntime::start() {
	if (deps_.enabled) service_.restore_checkpoints();
	if (surface_) surface_->restore();
	if (tick_) tick_->start();
	if (answers_) answers_->start();
	if (delivery_) delivery_->start();
}

void DailyGoalRuntime::stop() {
	if (answers_) answers_->stop();
	if (lane_) lane_->stop();
	//頼む口は先に止まっているので、待っている投稿にも読めなかったと返して終わる
	if (surface_ && surface_->waiting()) surface_->advance();
	if (tick_) tick_->stop();
	if (delivery_) delivery_->stop();
}

} // namespace concordia::app
