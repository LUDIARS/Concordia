// Domain: bug-bounty
#include "bounty/flow.hpp"

namespace concordia::bounty {

namespace {
constexpr int kMaxFailures = 3;
constexpr int kLaunchesPerTick = 3;
constexpr std::int64_t kLaunchGraceMs = 10 * 60000;
constexpr std::int64_t kMaxOpenReports = 30;

std::string id_of(const Json& report) { return report.at("id").get<std::string>(); }
std::int64_t failures_of(const Json& report) { return report.at("triage_failures").get<std::int64_t>(); }
std::string joined(const std::vector<std::string>& values) {
	std::string out;
	for (const auto& value : values) out += (out.empty() ? "" : ",") + value;
	return out;
}
} // namespace

void TriageService::tick() {
	int launched = 0;
	for (const auto& report : store_.with_status({"received"}, 50)) advance(report, launched);
}

void TriageService::advance(const Json& report, int& launched) {
	if (!report.at("triage_escalated_at").is_null()) return;
	if (org::text_of(report, "triage_run_id") && !reconcile(report)) return;
	const auto current = store_.report(id_of(report));
	if (!current || current->at("status") != "received" || org::text_of(*current, "triage_run_id")) return;
	if (failures_of(*current) >= kMaxFailures) return escalate(*current);
	if (launched < kLaunchesPerTick && launch(*current)) ++launched;
}

bool TriageService::reconcile(const Json& report) {
	const auto id = id_of(report);
	const auto run = ports_.run(*org::text_of(report, "triage_run_id"));
	const auto now = store_.now();
	if (!run && !report.at("triage_started_at").is_null() && now - report.at("triage_started_at").get<std::int64_t>() < kLaunchGraceMs) return false;
	if (run && run->state == Run::State::waiting) return false;
	if (run && run->state == Run::State::done) {
		try {
			accept_result(id, run->runner_id, triage_json(run->summary));
		} catch (const BountyError& error) {
			if (ports_.log) ports_.log("bounty triage result refused report=" + id + " error=" + error.code + " " + joined(error.details));
			//失敗の数は accept_result が書いた。走行は終わっているので外して、次の回で積み直す
			store_.update(id, "received", Json{{"triage_run_id", nullptr}}, std::nullopt, now);
		}
		return true;
	}
	store_.update(id, "received", Json{{"triage_run_id", nullptr}, {"triage_failures", failures_of(report) + 1}},
		HistoryEntry{"triage_result", "system", std::nullopt, std::nullopt, run ? "run_failed_without_result" : "launch_lost"}, now);
	return true;
}

bool TriageService::launch(const Json& report) {
	const auto id = id_of(report);
	const auto project = org::text_of(report, "project_code").value_or("");
	if (project.empty() || !ports_.is_registered(project)) {
		//対象の決まらない報告はランナーに渡せない。権限者へ回す
		escalate(report, "対象プロジェクトの作業領域を決められません");
		return false;
	}
	const auto run_id = store_.new_uuid();
	const auto now = store_.now();
	if (!store_.update(id, "received", Json{{"triage_run_id", run_id}, {"triage_started_at", now}}, std::nullopt, now)) return false;
	auto nonce = store_.new_uuid();
	std::erase(nonce, '-');
	try {
		ports_.launch(run_id, project, triage_brief(report, store_.open_for_project(project, id, kMaxOpenReports), nonce));
	} catch (const std::exception& error) {
		store_.update(id, "received", Json{{"triage_run_id", nullptr}, {"triage_failures", failures_of(report) + 1}},
			HistoryEntry{"triage_result", "system", std::nullopt, std::nullopt, "launch_failed"}, store_.now());
		if (ports_.log) ports_.log("bounty triage launch failed report=" + id + ": " + error.what());
		return false;
	}
	store_.record(id, {"triage_result", "system", std::nullopt, std::nullopt, "launched:" + run_id}, now);
	return true;
}

std::string TriageService::accept_result(const std::string& report_id, const std::string& runner_id, const Json& raw) {
	const auto report = store_.report(report_id);
	if (!report) throw BountyError("report_not_found");
	if (report->at("status") != "received") throw BountyError("not_awaiting_triage");
	const auto now = store_.now();
	TriageResult result;
	try {
		result = read_triage_result(raw, *report, [this](const std::string& id) { return store_.report(id); });
	} catch (const BountyError& error) {
		const auto failures = failures_of(*report) + 1;
		store_.update(report_id, "received", Json{{"triage_failures", failures}}, HistoryEntry{"triage_result", "ai", runner_id, std::nullopt, "invalid:" + joined(error.details)}, now);
		if (failures >= kMaxFailures) escalate(store_.report(report_id).value_or(*report));
		throw;
	}
	const auto& to = result.verdict;	//採否の名前と状態の名前は同じ
	Json patch{{"verdict", result.verdict}, {"verdict_reason", result.reason}, {"severity", org::or_null(result.severity)}, {"sensitive", result.sensitive ? 1 : 0},
		{"self_inflicted", result.self_inflicted ? 1 : 0}, {"hotfix_eligible", result.hotfix_eligible ? 1 : 0}, {"duplicate_of", org::or_null(result.duplicate_of)},
		{"public_title", org::or_null(result.public_title)}, {"public_summary", org::or_null(result.public_summary)}, {"triaged_at", now}, {"triage_run_id", nullptr}, {"triage_failures", 0}};
	if (to == "needs_info") patch["info_requested_at"] = now;
	if (!store_.move(*report, to, patch, {"triage_result", "ai", runner_id}, now)) throw BountyError("state_changed");
	const auto updated = store_.report(report_id).value();
	const bool delivered = ports_.reply(updated, triage_reply(updated));
	store_.record(report_id, {"notified", "system", std::nullopt, std::nullopt, delivered ? "triage_delivered" : "triage_failed"}, store_.now());
	if (to == "accepted") fix_.on_accepted(report_id);
	return to;
}

void TriageService::escalate(const Json& report, const std::string& detail) {
	if (!report.at("triage_escalated_at").is_null()) return;
	const auto now = store_.now();
	const auto id = id_of(report);
	if (store_.update(id, std::nullopt, Json{{"triage_escalated_at", now}}, HistoryEntry{"triage_result", "system", std::nullopt, std::nullopt, "escalated"}, now)) {
		ports_.notify_authority(authority_notice("triage_escalated", id, detail));
	}
}

} // namespace concordia::bounty
