// Domain: nexus-intake
#include "nexus/session_view.hpp"

#include "checkouts/lock.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <tuple>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kRecentEndedMax = 20;
//work/session-work-phase.ts の「記録なし」
constexpr const char* kPhaseLabel = "未確認";
constexpr const char* kPhaseReason = "作業段階が未記録です。設計の状態を確認してください。";

bool finished(const std::string& state) { return state == "ended" || state == "archived"; }

std::string repo_of(const SessionView& session) { return session.observation.project_key.value_or(""); }

Json work_phase_json() {
	return Json{{"phase", "unknown"}, {"revision", 0}, {"design_summary", ""}, {"approval_reference", nullptr}, {"reason", kPhaseReason}, {"updated_at", nullptr}};
}

Json progress_status_json() {
	Json phase = Json{{"phase", "unknown"}, {"label", kPhaseLabel}, {"revision", 0}, {"design_summary", ""}, {"reason", kPhaseReason},
		{"approval_reference", nullptr}, {"updated_at", nullptr}};
	return Json{{"kind", "progress_status"}, {"plan", nullptr}, {"work_phase", std::move(phase)}};
}

//観測の欄をそのまま見せる (TS 版の metadata の場所)。project は組織の欄が読む鍵
Json metadata_json(const SessionView& session) {
	const auto& o = session.observation;
	Json out = Json::object();
	if (o.project_key) out["project"] = *o.project_key;
	out["source"] = "nexus";
	out["nexus"] = Json{{"site_id", session.site_id}, {"state", o.state}, {"environment", o.environment}, {"lictor", o.lictor}, {"task_keys", o.task_keys},
		{"pr_url", o.pr_url ? Json(*o.pr_url) : Json(nullptr)}, {"received_at", shared::format_iso_ms(session.received_at_ms)}, {"stale", session.stale}};
	return out;
}

//走行の状態 → 進捗ボードの分類。dots への報告 (control-session.md) の対応の逆向き
std::pair<Json, std::string> classification(const SessionView& session) {
	if (session.stale) return {nullptr, "拠点からの報告が 15 分より長く届いていません"};
	const auto& state = session.observation.state;
	if (state == "active") return {"working", "Nexus の観測: 作業中"};
	if (state == "waiting") return {"human_wait", "Nexus の観測: 人の判断か結果を待っています"};
	if (state == "idle") return {"stalled", "Nexus の観測: 動いていません"};
	return {nullptr, "Nexus の観測: 状態が分かりません"};
}

} // namespace

std::string SessionView::monitor_status() const {
	if (finished(observation.state)) return "ended";
	return stale || observation.state == "unknown" ? "lost" : "active";
}

std::vector<SessionView> visible_sessions(ObservationStore& store, const std::map<std::string, std::string>& owners, const hub::Viewer& viewer,
	std::int64_t now_ms) {
	std::vector<SessionView> out;
	for (auto& site : store.view(now_ms)) {
		if (!hub::can_see(viewer, owner_for(owners, site.site_id))) continue;
		for (auto& entry : site.entries) {
			SessionView view;
			view.site_id = site.site_id;
			view.observed_at_sec = shared::parse_iso_ms(entry.observation.observed_at).value_or(entry.received_at_ms) / 1000;
			view.received_at_ms = entry.received_at_ms;
			view.stale = now_ms - entry.received_at_ms > kStaleAfterMs;
			view.observation = std::move(entry.observation);
			out.push_back(std::move(view));
		}
	}
	std::sort(out.begin(), out.end(), [](const SessionView& a, const SessionView& b) {
		return std::tie(b.observed_at_sec, a.observation.native_session_id, a.site_id) < std::tie(a.observed_at_sec, b.observation.native_session_id, b.site_id);
	});
	return out;
}

Json monitor_session_json(const SessionView& session) {
	const auto& o = session.observation;
	Json out = Json::object();
	out["id"] = o.native_session_id;
	out["provider"] = o.provider;
	out["repo_path"] = repo_of(session);
	out["repo_origin"] = nullptr;
	out["target_project"] = nullptr;
	out["branch"] = nullptr;
	out["host"] = session.site_id;
	out["team_id"] = nullptr;
	out["department_id"] = nullptr;
	out["started_at"] = nullptr;
	out["ended_at"] = nullptr;
	out["status"] = session.monitor_status();
	out["last_seen_at"] = session.observed_at_sec;
	out["current_task"] = nullptr;
	out["work_phase"] = work_phase_json();
	out["progress_status"] = progress_status_json();
	out["escalation_mode"] = false;
	out["metadata"] = metadata_json(session);
	return out;
}

Json monitor_json(const std::vector<SessionView>& sessions) {
	Json active = Json::array();
	Json lost = Json::array();
	Json ended = Json::array();
	std::vector<std::pair<std::string, std::int64_t>> repos;
	for (const auto& session : sessions) {
		const auto status = session.monitor_status();
		if (status == "ended") {
			if (ended.size() < kRecentEndedMax) ended.push_back(monitor_session_json(session));
			continue;
		}
		if (status == "lost") {
			lost.push_back(monitor_session_json(session));
			continue;
		}
		Json row = monitor_session_json(session);
		row["last_user_message"] = nullptr;
		row["sufficiency"] = nullptr;
		active.push_back(std::move(row));
		//どのプロジェクトか分からない走行どうしは、同じ物を触っているとは言えないので数えない
		const auto repo = repo_of(session);
		if (repo.empty()) continue;
		const auto it = std::find_if(repos.begin(), repos.end(), [&](const auto& r) { return r.first == repo; });
		if (it == repos.end()) repos.emplace_back(repo, 1);
		else ++it->second;
	}
	Json counts = Json::array();
	for (const auto& [key, count] : repos) counts.push_back(Json{{"key", key}, {"count", count}});
	return Json{{"active", std::move(active)}, {"lost", std::move(lost)}, {"recent_ended", std::move(ended)}, {"repos", std::move(counts)}};
}

Json conflicts_json(const std::vector<SessionView>& sessions, const ConflictQuery& query) {
	Json conflicts = Json::array();
	std::int64_t same_repo = 0;
	//呼ぶ側は checkout の道か owner/repo で尋ね、観測はプロジェクトの鍵だけを持つので、道の最後の名前でも照らす
	const auto wanted = checkouts::normalize_repo_key(query.repo);
	const auto wanted_name = wanted.substr(wanted.find_last_of('/') + 1);
	for (const auto& session : sessions) {
		if (query.workspace_root) break;
		if (session.monitor_status() != "active" || session.observation.native_session_id == query.exclude_session) continue;
		const auto key = checkouts::normalize_repo_key(repo_of(session));
		if (key.empty() || (key != wanted && key != wanted_name)) continue;
		++same_repo;
		//観測に枝は無い。枝で尋ねられても、違う枝だとは言えないので、同じリポの走行をそのまま出す (branch は null)
		conflicts.push_back(monitor_session_json(session));
	}
	Json branches = Json::array();
	if (same_repo > 0) branches.push_back(Json{{"branch", "(detached)"}, {"count", same_repo}});
	return Json{{"repo", query.repo}, {"branch", query.branch ? Json(*query.branch) : Json(nullptr)}, {"workspace_root", query.workspace_root},
		{"conflicts", std::move(conflicts)}, {"branches", std::move(branches)}};
}

Json control_session_json(const SessionView& session) {
	const auto& o = session.observation;
	auto [status, reason] = classification(session);
	Json out = Json::object();
	out["session_id"] = o.native_session_id;
	out["project"] = repo_of(session);
	out["branch"] = nullptr;
	out["followup_state"] = nullptr;
	out["fingerprint"] = nullptr;
	out["unchanged_count"] = 0;
	out["current_task"] = nullptr;
	out["side_summary"] = nullptr;
	out["side_reported_at"] = nullptr;
	//観測の時刻は活動の時刻ではない。動いていると報告された走行だけ、その時刻を最後の活動とみなす
	out["last_activity_at"] = o.state == "active" ? Json(session.observed_at_sec) : Json(nullptr);
	out["updated_at"] = session.received_at_ms / 1000;
	out["digested_fingerprint"] = nullptr;
	out["status"] = std::move(status);
	out["status_reason"] = std::move(reason);
	out["classified_at"] = session.received_at_ms / 1000;
	out["nudge_count"] = 0;
	out["nudge_last_at"] = nullptr;
	out["unresponsive_reported_at"] = nullptr;
	out["last_skip_reason"] = nullptr;
	out["link"] = nullptr;
	out["plan"] = Json{{"steps", Json::array()}, {"desktop_plan_status", nullptr},
		{"work_phase", Json{{"phase", "unknown"}, {"label", kPhaseLabel}, {"design_summary", ""}}}};
	Json tasks = Json::array();
	for (const auto& key : o.task_keys) tasks.push_back(Json{{"reference", key}, {"status", ""}, {"state", "unknown"}});
	out["progress"] = Json{{"steps_completed", 0}, {"steps_total", 0}, {"followup_rate", nullptr},
		{"tasks", Json{{"state", "ok"}, {"items", std::move(tasks)}}}};
	return out;
}

Json control_sessions_json(const std::vector<SessionView>& sessions) {
	std::vector<const SessionView*> rows;
	for (const auto& session : sessions) {
		if (!finished(session.observation.state)) rows.push_back(&session);
	}
	std::stable_sort(rows.begin(), rows.end(), [](const SessionView* a, const SessionView* b) {
		return std::pair(repo_of(*a), a->observation.native_session_id) < std::pair(repo_of(*b), b->observation.native_session_id);
	});
	Json items = Json::array();
	for (const auto* row : rows) items.push_back(control_session_json(*row));
	return items;
}

} // namespace concordia::nexus
