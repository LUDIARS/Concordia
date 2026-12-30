// Domain: bug-bounty
#include "bounty/flow.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <limits>

namespace concordia::bounty {

namespace {
constexpr std::int64_t kActioRetryMs = 10 * 60000;
constexpr std::int64_t kLaunchGraceMs = 10 * 60000;
constexpr std::int64_t kDayMs = 24 * 3600000LL;
constexpr std::int64_t kJstMs = 9 * 3600000LL;

std::string id_of(const Json& report) { return report.at("id").get<std::string>(); }

//日本時間の今日の始まり
std::int64_t start_of_day(std::int64_t now) { return (now + kJstMs) / kDayMs * kDayMs - kJstMs; }

//待てば直るかもしれない失敗だけ、間を空けてやり直す
bool is_due(const Json& report, std::int64_t now) {
	const auto error = org::text_of(report, "actio_task_error");
	if (error && !error->starts_with("actio_unavailable:")) return false;
	const auto& attempted = report.at("actio_task_attempted_at");
	return attempted.is_null() || now - attempted.get<std::int64_t>() >= kActioRetryMs;
}
} // namespace

void FixService::on_accepted(const std::string& report_id) {
	ensure_task(report_id);
	maybe_hotfix(report_id);
}

bool FixService::retry_task(const std::string& report_id) {
	const auto report = store_.report(report_id);
	if (!report) throw BountyError("report_not_found");
	if (report->at("status") != "accepted") throw BountyError(org::text_of(*report, "actio_task_ref").value_or("").empty() ? "not_accepted" : "task_exists");
	const bool created = ensure_task(report_id);
	if (created) maybe_hotfix(report_id);
	return created;
}

void FixService::tick() {
	const auto now = store_.now();
	for (const auto& report : store_.with_status({"accepted"}, 50)) {
		if (is_due(report, now)) on_accepted(id_of(report));
	}
	for (const auto& report : store_.with_status({"fixing"}, 50)) reconcile_hotfix(report);
	for (const auto& report : store_.with_status({"fix_pending"}, 100)) {
		if (!org::text_of(report, "actio_task_ref") || !org::text_of(report, "project_code") || org::text_of(report, "fix_pr")) continue;
		if (const auto number = ports_.pull_request_of_task(report)) record_pull_request(report, *number);
	}
}

bool FixService::ensure_task(const std::string& report_id) {
	const auto report = store_.report(report_id);
	if (!report || report->at("status") != "accepted" || org::text_of(*report, "actio_task_ref") || !org::text_of(*report, "project_code")) return false;
	const auto now = store_.now();
	ActioTask task;
	try {
		task = ports_.create_task(*report, fix_task_title(*report), fix_task_description(*report));
	} catch (const std::exception& error) {
		task = {"", "actio_unavailable", error.what()};
	}
	if (!task.error.empty()) {
		const auto detail = lapilli::text::js_slice(task.detail, 0, 1000);
		const auto message = task.error + ":" + lapilli::text::js_slice(shared::clip_text(detail, std::numeric_limits<std::size_t>::max()), 0, 300);
		store_.update(report_id, "accepted", Json{{"actio_task_error", message}, {"actio_task_attempted_at", now}},
			HistoryEntry{"task_created", "system", std::nullopt, std::nullopt, "failed:" + task.error}, now);
		if (ports_.log) ports_.log("bounty actio task failed report=" + report_id + " error=" + task.error);
		return false;
	}
	return store_.move(*report, "fix_pending", Json{{"actio_task_ref", task.reference}, {"actio_task_error", nullptr}, {"actio_task_attempted_at", now}},
		{"task_created", "system", task.reference}, now);
}

void FixService::maybe_hotfix(const std::string& report_id) {
	const auto report = store_.report(report_id);
	const auto project = report ? org::text_of(*report, "project_code") : std::nullopt;
	if (!project) return;
	const auto now = store_.now();
	const HotfixLimits limits{ports_.revisor_workflow(*project), store_.hotfixes_since(*project, start_of_day(now)), ports_.hotfix_daily_limit()};
	if (!may_hotfix(*report, limits)) return;
	const auto run_id = store_.new_uuid();
	//予約と遷移を先に書く。同じ報告の hotfix を二重に積まない
	if (!store_.move(*report, "fixing", Json{{"hotfix_run_id", run_id}, {"hotfix_started_at", now}}, {"hotfix_started", "system", run_id}, now)) return;
	auto nonce = store_.new_uuid();
	std::erase(nonce, '-');
	try {
		ports_.launch(run_id, *project, fix_brief(*report, nonce));
	} catch (const std::exception& error) {
		if (const auto fixing = store_.report(report_id)) return_to_pending(*fixing, error.what());
	}
}

void FixService::reconcile_hotfix(const Json& report) {
	const auto run_id = org::text_of(report, "hotfix_run_id");
	if (!run_id || !org::text_of(report, "project_code")) return;
	const auto run = ports_.run(*run_id);
	if (!run) {
		const auto& started = report.at("hotfix_started_at");
		if (started.is_null() || store_.now() - started.get<std::int64_t>() >= kLaunchGraceMs) return_to_pending(report, "run_not_found");
		return;
	}
	if (run->state == Run::State::waiting) return;
	if (const auto number = pull_request_number(run->result_url)) return record_pull_request(report, *number);
	return_to_pending(report, run->state == Run::State::done ? "run_completed_without_pr" : "run_failed_without_pr");
}

void FixService::record_pull_request(const Json& report, const std::string& number) {
	store_.move(report, "fix_submitted", Json{{"fix_pr", number}}, {"pr_recorded", "system", number}, store_.now());
}

void FixService::return_to_pending(const Json& report, const std::string& reason) {
	const auto run_id = org::text_of(report, "hotfix_run_id").value_or("");
	if (report.at("status") != "fixing" || !store_.move(report, "fix_pending", Json::object(), {"hotfix_started", "system", run_id + ":" + reason}, store_.now())) return;
	ports_.notify_authority(authority_notice("hotfix_failed", id_of(report), reason));
}

} // namespace concordia::bounty
