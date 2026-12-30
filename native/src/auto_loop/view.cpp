// Domain: auto-loop
#include "auto_loop/view.hpp"

#include "auto_loop/business_day.hpp"
#include "nexus/visibility.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace concordia::auto_loop {

using org::Json;

namespace {

std::string reason_text(const std::string& code) {
	static const std::map<std::string, std::string> kTexts = {
		{"disabled", "Cc が、Nexus からのオートループの報告を受けていません (CONCORDIA_NEXUS_LOOP が切)。"},
		{"no_report", "オートループの状況を知らせている Nexus がありません。"},
		{"switched_off", "Nexus のオートループは OFF です。"},
		{"owner_unknown", "持ち主の Actio の利用者が Nexus の設定に無いので、個人タスクかどうかを確かめられません。"},
		{"settings_not_approved", "Nexus の設定ファイルでは ON ですが、持ち主がまだ Cc で認めていません。"},
		{"scheduler_not_running", "Nexus の巡回が動いていません。"},
	};
	const auto it = kTexts.find(code);
	return it == kTexts.end() ? "Nexus が止まっている理由: " + code : it->second;
}

Json reasons_json(const std::vector<std::string>& codes) {
	Json out = Json::array();
	for (const auto& code : codes) out.push_back(Json{{"code", code}, {"text", reason_text(code)}});
	return out;
}

struct Merged {
	bool enabled = false;
	LoopCounts counts;
};
void add(LoopCounts& total, const LoopCounts& one) {
	total.waiting = std::max(total.waiting, one.waiting);
	total.processing += one.processing;
	total.human_reply += one.human_reply;
	total.implemented_review += one.implemented_review;
	total.failed += one.failed;
	total.timed_out += one.timed_out;
}
void add(std::map<std::string, Merged>& total, const std::vector<ScopeLine>& lines) {
	for (const auto& line : lines) {
		auto& item = total[line.name];
		item.enabled = item.enabled || line.enabled;
		add(item.counts, line.counts);
	}
}

Json lines_json(const std::vector<ScopeLine>& lines, const char* key) {
	Json out = Json::array();
	for (const auto& line : lines) out.push_back(Json{{key, line.name}, {"enabled", line.enabled}, {"counts", line.counts.to_json()}});
	return out;
}

Json site_json(const SiteLoop& site, const std::map<std::string, std::string>& names, const std::map<std::string, std::string>& owners, std::int64_t now) {
	const auto name = names.find(site.site_id);
	const auto owner = owners.find(site.site_id);
	const auto& report = site.report;
	return Json{{"siteId", site.site_id}, {"siteName", name == names.end() ? Json(nullptr) : Json(name->second)}, {"ownerUserId", owner == owners.end() ? Json(nullptr) : Json(owner->second)},
		{"receivedAt", shared::format_iso_ms(site.received_at)}, {"state", site.fresh(now) ? "reporting" : "unknown"}, {"switchedOn", report.switched_on}, {"running", report.running && site.fresh(now)},
		{"stampede", report.stampede}, {"scope", report.scope}, {"stopReasons", reasons_json(report.stop_reasons)}, {"totals", report.totals.to_json()},
		{"slots", Json{{"used", report.slots_used}, {"limit", report.slots_limit}}}, {"tasksState", report.tasks_state}, {"projects", lines_json(report.projects, "code")},
		{"categories", lines_json(report.categories, "label")}};
}

//state: held (持っている)・unknown (結果が分からない。拠点の報告が途絶えた物も含む)。releasable は、人が空けられるか
Json claim_json(const Claim& claim, const std::set<std::string>& reporting) {
	const bool unknown = claim.state != "held" || !reporting.contains(claim.site_id);
	return Json{{"siteId", claim.site_id}, {"claimId", claim.claim_id}, {"reference", claim.reference}, {"project", claim.project}, {"state", unknown ? "unknown" : "held"}, {"releasable", unknown},
		{"approved", claim.card_id.has_value()}, {"claimedAt", shared::format_iso_ms(claim.claimed_at)}, {"updatedAt", shared::format_iso_ms(claim.updated_at)}};
}

struct Loaded {
	std::int64_t now = 0;
	std::vector<SiteLoop> sites;
	std::vector<Claim> claims;
	std::map<std::string, std::string> names;
	std::set<std::string> reporting;
};
Loaded load(const ViewDeps& deps) {
	Loaded out;
	out.now = deps.now_ms();
	out.sites = deps.store->sites();
	out.claims = deps.store->open_claims();
	if (deps.sites) {
		for (const auto& site : deps.sites()) {
			if (site.name) out.names[site.site_id] = *site.name;
		}
	}
	for (const auto& site : out.sites) {
		if (site.fresh(out.now)) out.reporting.insert(site.site_id);
	}
	return out;
}

} // namespace

Json admin_loop_json(const ViewDeps& deps) {
	const auto data = load(deps);
	std::map<std::string, Merged> projects;
	std::map<std::string, Merged> categories;
	LoopCounts totals;
	std::int64_t used = 0;
	std::int64_t limit = 0;
	bool stampede = false;
	bool running = false;
	bool all_ready = !data.reporting.empty();
	std::vector<std::string> reasons;
	Json sites = Json::array();
	for (const auto& site : data.sites) {
		sites.push_back(site_json(site, data.names, deps.owners, data.now));
		if (!data.reporting.contains(site.site_id)) continue;
		const auto& report = site.report;
		add(projects, report.projects);
		add(categories, report.categories);
		add(totals, report.totals);
		used += report.slots_used;
		limit += report.slots_limit;
		stampede = stampede || report.stampede;
		running = running || report.running;
		all_ready = all_ready && report.tasks_state == "ready";
		for (const auto& reason : report.stop_reasons) {
			if (std::find(reasons.begin(), reasons.end(), reason) == reasons.end()) reasons.push_back(reason);
		}
	}
	if (!deps.enabled) reasons = {"disabled"};
	else if (data.reporting.empty()) reasons = {"no_report"};
	else if (!running && reasons.empty()) reasons = {"scheduler_not_running"};
	running = running && deps.enabled;
	if (running) reasons.clear();

	Json project_rows = Json::array();
	for (const auto& [code, name] : deps.projects ? deps.projects() : std::vector<ProjectName>{}) {
		const auto& item = projects[code];
		project_rows.push_back(Json{{"code", code}, {"project", name}, {"enabled", item.enabled}, {"counts", item.counts.to_json()}});
		projects.erase(code);
	}
	//Cc の登録簿に無いコード。入なのに見えない、ということが無いように出す
	for (const auto& [code, item] : projects) project_rows.push_back(Json{{"code", code}, {"project", "(Cc に未登録)"}, {"enabled", item.enabled}, {"counts", item.counts.to_json()}});

	std::vector<std::string> labels;
	for (const auto& [label, item] : categories) labels.push_back(label);
	std::stable_sort(labels.begin(), labels.end(), [](const auto& a, const auto& b) { return taskflow::locale_compare(a, b) < 0; });
	Json category_rows = Json::array();
	for (const auto& label : labels) category_rows.push_back(Json{{"label", label}, {"enabled", categories[label].enabled}, {"available", true}, {"counts", categories[label].counts.to_json()}});

	Json claims = Json::array();
	for (const auto& claim : data.claims) claims.push_back(claim_json(claim, data.reporting));
	const char* tasks_state = all_ready ? "ready" : "stale";
	return Json{{"projects", std::move(project_rows)}, {"categories", std::move(category_rows)}, {"stampede", stampede}, {"totals", totals.to_json()}, {"slots", Json{{"used", used}, {"limit", limit}}},
		{"reportTime", kReportTime}, {"timeZone", "Asia/Tokyo"}, {"tasksState", tasks_state}, {"categoriesState", tasks_state}, {"effective", Json{{"running", running}, {"reasons", reasons_json(reasons)}}},
		{"managedBy", "nexus"}, {"sites", std::move(sites)}, {"claims", std::move(claims)}};
}

Json own_loop_json(const ViewDeps& deps, const hub::Viewer& viewer) {
	const auto own = nexus::own_sites(deps.owners, viewer);
	const auto mine = [&](const std::string& site_id) { return std::find(own.begin(), own.end(), site_id) != own.end(); };
	const auto data = load(deps);
	Json sites = Json::array();
	for (const auto& site : data.sites) {
		if (mine(site.site_id)) sites.push_back(site_json(site, data.names, deps.owners, data.now));
	}
	Json claims = Json::array();
	for (const auto& claim : data.claims) {
		if (mine(claim.site_id)) claims.push_back(claim_json(claim, data.reporting));
	}
	return Json{{"schemaVersion", 1}, {"scope", "mine"}, {"sites", std::move(sites)}, {"claims", std::move(claims)}};
}

} // namespace concordia::auto_loop
