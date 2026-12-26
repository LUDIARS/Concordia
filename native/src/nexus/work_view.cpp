// Domain: nexus-intake
#include "nexus/work_view.hpp"

#include "nexus/intake.hpp"
#include "nexus/visibility.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr const char* kNoProject = "(プロジェクトなし)";

//状態ごとの件数。画面が鍵の有無を気にしないよう、0 も出す
using Counts = std::map<std::string, std::int64_t>;
constexpr std::array<const char*, 6> kStates = {"active", "waiting", "blocked", "done", "stopped", "unknown"};

struct Project {
	std::optional<std::string> key;	//無いのはプロジェクトの無い作業
	Counts counts;
	std::int64_t total = 0;
	std::vector<const WorkRow*> rows;	//見せてよい作業だけ (新しい順)
};

std::string state_of(const WorkRow& row, std::int64_t now) { return !is_finished(row.item.state) && now - row.received_at > kStaleAfterMs ? "unknown" : row.item.state; }

Json counts_json(const Counts& counts) {
	Json out = Json::object();
	for (const char* state : kStates) {
		const auto it = counts.find(state);
		out[state] = it == counts.end() ? 0 : it->second;
	}
	return out;
}

bool identified(const hub::Viewer& viewer) { return viewer.is_admin || viewer.user_id; }

//プロジェクトの名前の順。プロジェクトの無い作業は最後
template <class Visible>
std::vector<Project> projects_of(const std::vector<WorkRow>& rows, std::int64_t now, Visible&& visible) {
	std::map<std::pair<bool, std::string>, Project> grouped;
	for (const auto& row : rows) {
		auto& project = grouped[{!row.item.project_key, row.item.project_key.value_or("")}];
		project.key = row.item.project_key;
		++project.counts[state_of(row, now)];
		++project.total;
		if (visible(row)) project.rows.push_back(&row);
	}
	std::vector<Project> out;
	for (auto& [key, project] : grouped) out.push_back(std::move(project));
	return out;
}

} // namespace

Json own_work_json(const WorkViewDeps& deps, const hub::Viewer& viewer) {
	const auto now = deps.now_ms();
	const auto own = own_sites(deps.owners, viewer);
	Json items = Json::array();
	for (const auto& row : deps.store->rows(now)) {
		if (std::find(own.begin(), own.end(), row.site_id) == own.end()) continue;
		items.push_back(Json{{"siteId", row.site_id}, {"workId", row.item.work_id}, {"runId", org::or_null(row.item.run_id)}, {"projectKey", org::or_null(row.item.project_key)},
			{"title", row.item.title}, {"state", state_of(row, now)}, {"reportedState", row.item.state},
			{"startedAt", row.item.started_at ? Json(shared::format_iso_ms(*row.item.started_at)) : Json(nullptr)}, {"updatedAt", shared::format_iso_ms(row.item.updated_at)},
			{"receivedAt", shared::format_iso_ms(row.received_at)}});
	}
	return Json{{"schemaVersion", 1}, {"scope", "mine"}, {"items", std::move(items)}};
}

Json org_work_json(const WorkViewDeps& deps, const hub::Viewer& viewer) {
	const auto now = deps.now_ms();
	const bool details = deps.org_details && identified(viewer);
	std::map<std::string, std::string> names;
	if (details && deps.sites) {
		for (const auto& site : deps.sites()) names[site.site_id] = site.name.value_or(site.site_id);
	}
	const auto rows = deps.store->rows(now);
	Json projects = Json::array();
	for (const auto& project : projects_of(rows, now, [&](const WorkRow&) { return details; })) {
		Json item{{"projectKey", org::or_null(project.key)}, {"total", project.total}, {"states", counts_json(project.counts)}};
		if (details) {
			Json items = Json::array();
			for (const auto* row : project.rows) {
				const auto name = names.find(row->site_id);
				const auto owner = deps.owners.find(row->site_id);
				items.push_back(Json{{"siteId", row->site_id}, {"siteName", name == names.end() ? row->site_id : name->second},
					{"ownerUserId", owner == deps.owners.end() ? Json(nullptr) : Json(owner->second)}, {"title", row->item.title}, {"state", state_of(*row, now)},
					{"updatedAt", shared::format_iso_ms(row->item.updated_at)}});
			}
			item["items"] = std::move(items);
		}
		projects.push_back(std::move(item));
	}
	return Json{{"schemaVersion", 1}, {"scope", "org"}, {"details", details}, {"projects", std::move(projects)}};
}

Json work_repos_json(const WorkViewDeps& deps, const hub::Viewer& viewer) {
	const auto now = deps.now_ms();
	const auto own = own_sites(deps.owners, viewer);
	const bool details = deps.org_details && identified(viewer);
	const auto rows = deps.store->rows(now);
	struct Repo {
		Json json;
		std::string name;
		bool contended = false;
		std::optional<std::int64_t> updated_at;
	};
	std::vector<Repo> repos;
	for (const auto& project : projects_of(rows, now, [&](const WorkRow& row) { return details || std::find(own.begin(), own.end(), row.site_id) != own.end(); })) {
		Repo repo;
		repo.name = project.key.value_or(kNoProject);
		Json sessions = Json::array();
		std::set<std::string> ids;
		int active = 0;
		for (const auto* row : project.rows) {
			//見せてよい作業の時刻だけ。ほかの人がいつ動いたかは出さない
			repo.updated_at = std::max(repo.updated_at.value_or(0), row->item.updated_at / 1000);
			if (is_finished(row->item.state)) continue;	//TS 版は終わったセッションを出さない
			const auto state = state_of(*row, now);
			const std::string status = state == "unknown" ? "lost" : state == "blocked" ? "blocked" : "active";
			active += status == "active";
			//走行 1 本に作業が 2 つあれば、2 つめからは作業 ID を使う (画面は id を鍵にする)
			auto id = row->item.run_id.value_or(row->item.work_id);
			if (!ids.insert(id).second) {
				id = row->item.work_id;
				ids.insert(id);
			}
			sessions.push_back(Json{{"id", id}, {"branch", nullptr}, {"status", status}, {"current_task", row->item.title}});
		}
		repo.contended = active >= 2;
		//枝と worktree は集めない。画面が「既定の枝に居ない」の赤い枠を出さないよう on_default_branch は true にする
		repo.json = Json{{"name", repo.name}, {"path", repo.name}, {"branch", nullptr}, {"detached", false}, {"is_worktree", false}, {"default_branch", nullptr}, {"on_default_branch", true},
			{"worktrees", Json::array()}, {"extra_worktree_count", 0}, {"updated_at", repo.updated_at ? Json(*repo.updated_at) : Json(nullptr)}, {"sessions", std::move(sessions)},
			{"error", nullptr}, {"work_counts", counts_json(project.counts)}};
		repos.push_back(std::move(repo));
	}
	//TS 版 compareByActivity: 動いている作業が 2 つ以上 → 新しい順 (不明は後ろ) → 名前
	std::stable_sort(repos.begin(), repos.end(), [](const Repo& a, const Repo& b) {
		if (a.contended != b.contended) return a.contended;
		if (a.updated_at != b.updated_at) return a.updated_at.value_or(-1) > b.updated_at.value_or(-1);
		return taskflow::locale_compare(a.name, b.name) < 0;
	});
	Json list = Json::array();
	for (auto& repo : repos) list.push_back(std::move(repo.json));
	return Json{{"root", ""}, {"roots", Json::array()}, {"repos", std::move(list)}, {"refreshing", false},
		{"cache", Json{{"source", "fresh"}, {"age_ms", 0}, {"ttl_ms", 0}, {"stale_ms", 0}, {"generated_at", shared::format_iso_ms(now)}, {"refresh_duration_ms", 0}}}};
}

} // namespace concordia::nexus
