// Domain: nexus-intake
// @spec Nexus → Cc の観測とカードの受け口 (v1) / 2. 観測 `POST /v1/nexus/observations`
#include "nexus/machine_view.hpp"

#include <algorithm>
#include <map>
#include <tuple>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

struct Machine {
	MachineSite site;
	std::int64_t active = 0;
	std::int64_t lost = 0;
	std::int64_t ended = 0;
	std::optional<std::int64_t> last_seen_at;
};

} // namespace

Json machines_json(const std::vector<MachineSite>& sites, const std::vector<SessionView>& sessions, const ObservationStore& store, std::int64_t now_ms) {
	std::map<std::string, Machine> machines;
	for (const auto& site : sites) machines[site.site_id].site = site;
	for (const auto& session : sessions) {
		auto& machine = machines[session.site_id];
		machine.site.site_id = session.site_id;
		const auto status = session.monitor_status();
		++(status == "active" ? machine.active : status == "ended" ? machine.ended : machine.lost);
		machine.last_seen_at = std::max(machine.last_seen_at.value_or(session.observed_at_sec), session.observed_at_sec);
	}
	std::vector<std::pair<std::int64_t, Json>> rows;
	for (const auto& [id, machine] : machines) {
		const auto reported = store.last_report_ms(id);
		const bool fresh = reported && now_ms - *reported <= kStaleAfterMs;
		auto seen = machine.last_seen_at;
		if (!seen && reported) seen = *reported / 1000;
		if (!seen) seen = machine.site.last_seen_at;
		const auto known = [&](std::int64_t value) { return reported ? Json(value) : Json(nullptr); };
		rows.emplace_back(seen.value_or(-1), Json{{"host", id}, {"active", fresh ? Json(machine.active) : Json(nullptr)}, {"lost", known(machine.lost)}, {"ended", known(machine.ended)},
			{"abandoned", known(0)}, {"last_seen_at", seen ? Json(*seen) : Json(nullptr)}, {"name", machine.site.name ? Json(*machine.site.name) : Json(nullptr)},
			{"state", fresh ? "reporting" : "unknown"}, {"reason", fresh ? Json(nullptr) : Json(reported ? "report_stale" : "never_reported")},
			{"connected", machine.site.connected}, {"last_report_at", reported ? Json(*reported / 1000) : Json(nullptr)}});
	}
	//新しく見えた順。同じ時刻は拠点 ID の順 (map の順のまま)
	std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	Json out = Json::array();
	for (auto& [seen, row] : rows) out.push_back(std::move(row));
	return Json{{"machines", std::move(out)}};
}

} // namespace concordia::nexus
