// Domain: runtime-orchestration
#include "app/github_issue_runtime.hpp"

#include "admin/admin_settings.hpp"
#include "settings/github_config.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

namespace concordia::app {

namespace issues = github_issues;

namespace {

constexpr const char* kApprovalSource = "github-issue-approval";
constexpr std::size_t kCardSummary = 120;

} // namespace

GithubIssueRuntime::GithubIssueRuntime(GithubIssueRuntimeDeps deps) : deps_(std::move(deps)) {
	auto db = deps_.open_db();
	issues::ensure_schema(db);
	store_ = std::make_unique<issues::Store>(std::move(db), org::Clock{shared::now_ms, shared::random_uuid});
	issues::ServicePorts ports;
	ports.projects = [projects = deps_.projects] { return projects ? projects->list() : std::vector<projects::ProjectCodeRow>{}; };
	ports.settings = [this] { return settings(); };
	ports.submit = [ledger = deps_.ledger](const std::string& project, const std::string& brief, const std::optional<federation::TaskApproval>& approval) {
		if (!ledger) throw std::runtime_error("the federation task ledger is not available");
		federation::SubmitTaskInput input;
		input.project = project;
		input.provider = "claude";
		input.untrusted_input = true;	//Issue は誰でも書けるので、組織の専用ランナーだけが受け取る。信頼する人がラベルを付けても変わらない
		input.brief = brief;
		input.approval = approval;
		return ledger->submit(input).task_id;
	};
	ports.card_id = [cards = deps_.cards](const std::string& run_id) -> std::optional<std::string> {
		const auto card = cards ? cards->find_by_source(kApprovalSource, std::string(kApprovalSource) + ":" + run_id) : std::nullopt;
		return card ? std::optional(card->id) : std::nullopt;
	};
	ports.task = [this](const std::string& id) { return task(id); };
	ports.local_prs = deps_.local_prs;
	ports.push = [exec = deps_.exec, find = deps_.find_revisor](const std::string& repo_path, const std::string& branch, const std::string& actor) {
		const auto revisor = find();
		issues::push_branch(exec, revisor ? revisor->catalog_cwd : std::nullopt, repo_path, branch, actor);
	};
	ports.body_dir = deps_.body_dir;
	ports.log = deps_.log;
	service_ = std::make_unique<issues::Service>(*store_, issues::Gateway(deps_.gh), std::move(ports));
	if (!deps_.enabled) return;
	track_tick_ = std::make_unique<shared::Periodic>("github issue track", std::chrono::milliseconds(60000), std::chrono::milliseconds(20000), [this] { track(); }, deps_.log);
	poll_tick_ = std::make_unique<shared::Periodic>("github issue poll", std::chrono::milliseconds(static_cast<std::int64_t>(poll_minutes() * 60000)), std::chrono::milliseconds(45000),
		[this] { poll(); }, deps_.log);
}

bool GithubIssueRuntime::workflow_enabled() const {
	if (!deps_.config) return false;
	const auto stored = deps_.config->snapshot();
	return admin::AdminSettings(stored, *deps_.env).workflow("github").enabled;
}

issues::Settings GithubIssueRuntime::settings() const {
	if (!deps_.config) return {};
	const auto stored = deps_.config->snapshot();
	const settings::GithubConfig config(stored, *deps_.env);
	return {config.label(), config.trusted_actors(), config.base_branch()};
}

double GithubIssueRuntime::poll_minutes() const {
	const auto stored = deps_.config->snapshot();
	return settings::GithubConfig(stored, *deps_.env).poll_interval_min();
}

std::optional<issues::TaskState> GithubIssueRuntime::task(const std::string& id) const {
	using federation::AssignmentState;
	using Kind = issues::TaskState::Kind;
	const auto found = deps_.ledger ? deps_.ledger->get(id) : std::nullopt;
	if (!found) return std::nullopt;
	issues::TaskState out;
	out.summary = found->result ? found->result->summary : found->verdict ? found->verdict->reason : std::string();
	switch (found->state) {
	case AssignmentState::Queued:
	case AssignmentState::Leased: out.kind = Kind::running; break;
	case AssignmentState::Done: out.kind = Kind::done; break;
	case AssignmentState::Failed: out.kind = Kind::failed; break;
	case AssignmentState::NeedsHuman: out.kind = Kind::needs_human; break;
	case AssignmentState::Rejected: out.kind = Kind::rejected; break;
	}
	return out;
}

//TS 版の受信箱の「Issue 修正の承認待ち」。C++ 版の受信箱は空なので、管制カードだけに出す
void GithubIssueRuntime::sync_cards() {
	if (!deps_.cards) return;
	std::vector<control_cards::CardSourceItem> items;
	for (const auto& run : store_->list({"awaiting_approval"}, 200)) {
		control_cards::CardSourceItem item;
		item.source_kind = kApprovalSource;
		item.source_key = std::string(kApprovalSource) + ":" + run.id;
		item.card_kind = control_cards::CardKind::human_judgment;
		item.summary = shared::clip_text("Issue 修正の承認待ち: " + run.repo_origin + "#" + std::to_string(run.issue_number) + " " + run.issue_title + " (起票 @" + run.issue_author + " / ラベル @" +
				run.actor + ")", kCardSummary);
		item.raised_at = run.created_at;
		item.link = deps_.settings_url;
		items.push_back(std::move(item));
	}
	control_cards::sync_source_cards(*deps_.cards, kApprovalSource, items, shared::random_uuid, shared::now_ms());
}

void GithubIssueRuntime::track() {
	if (!workflow_enabled()) return;
	service_->track();
	sync_cards();
}

void GithubIssueRuntime::poll() {
	if (!workflow_enabled()) return;
	//GitHub の送り直しは数時間で止まる
	store_->prune_deliveries(issues::kDeliveryRetentionMs);
	const auto result = service_->poll();
	if (result.dispatched > 0 && deps_.log) deps_.log("github issues: poll scanned=" + std::to_string(result.scanned) + " dispatched=" + std::to_string(result.dispatched));
}

http::GithubRouteDeps GithubIssueRuntime::routes() {
	return {service_.get(), deps_.enabled, [this] { return workflow_enabled(); }, deps_.config, deps_.env, deps_.log};
}

std::string GithubIssueRuntime::describe() const {
	return std::string("github issue runs on (POST /v1/github/webhook; tasks go to the federation task ledger") + (workflow_enabled() ? ")" : "; the github workflow is off in the settings, nothing starts)");
}

void GithubIssueRuntime::start() {
	if (track_tick_) track_tick_->start();
	if (poll_tick_) poll_tick_->start();
}

void GithubIssueRuntime::stop() {
	if (track_tick_) track_tick_->stop();
	if (poll_tick_) poll_tick_->stop();
}

} // namespace concordia::app
