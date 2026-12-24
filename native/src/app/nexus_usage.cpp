// Domain: runtime-orchestration
#include "app/nexus_usage.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::app {

std::vector<nexus::MachineSite> machine_sites(const std::vector<federation::SiteRow>& rows, const std::vector<std::string>& connected) {
	std::vector<nexus::MachineSite> out;
	for (const auto& row : rows) {
		if (row.status != "active") continue;
		out.push_back({row.site_id, row.name, row.last_seen_at, std::find(connected.begin(), connected.end(), row.site_id) != connected.end()});
	}
	return out;
}

void connect_nexus_usage(http::RouteDeps& deps, nexus::UsageStore* store, federation::FederationRuntime* federation, bool enabled, std::function<void(const std::string&)> log) {
	if (enabled && !store) throw std::runtime_error("CONCORDIA_NEXUS_USAGE=1 needs CONCORDIA_DB_PATH");
	if (federation) deps.monitor.sites = [federation] { return machine_sites(federation->sites().list(), federation->connected_sites()); };
	deps.nexus.usage = {store, deps.nexus.owners, deps.monitor.sites, shared::now_ms};
	deps.nexus.usage_write_enabled = enabled;
	if (!enabled) return;
	if (federation) {
		federation->ledger().observe_results([store, log](const federation::FinishedAssignment& task) {
			try {
				store->record_task(task, shared::now_ms());
			} catch (const std::exception& error) {
				if (log) log("nexus usage: 割り当て " + task.assignment_id + " の使用量を残せませんでした: " + error.what());
			}
		});
	}
	if (log) log(std::string("nexus usage on (POST /v1/nexus/usage") + (federation ? " and task results)" : " needs CONCORDIA_FEDERATION_LISTEN=1)"));
}

} // namespace concordia::app
