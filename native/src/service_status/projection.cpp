// Domain: service-status
// @spec 子会社別のサービス稼働チャンネル
#include "service_status/projection.hpp"

#include <algorithm>
#include <map>

namespace concordia::service_status {

namespace {

bool contains(const std::vector<std::string>& values, const std::string& value) {
	return std::find(values.begin(), values.end(), value) != values.end();
}

ServiceIdentity identity(const StatusService& service) {
	ServiceIdentity id;
	id.code = service.code;
	id.name = service.name;
	id.project = service.project ? &*service.project : nullptr;
	id.repository = service.repository ? &*service.repository : nullptr;
	return id;
}

} // namespace

StatusProjection project_status(const StatusSnapshot& snapshot, const std::optional<StatusSelection>& selection, double now,
	const VisibilityPolicy& visibility) {
	StatusProjection out;
	for (const auto& site : snapshot.sites) {
		if (!selection || (public_site(site.name, visibility) && contains(selection->sites, site.id))) out.sites.push_back(site);
	}
	std::map<std::string, const StatusSite*> by_id;
	for (const auto& site : out.sites) by_id[site.id] = &site;
	for (const auto& service : snapshot.services) {
		const auto it = by_id.find(service.site_id);
		if (it == by_id.end()) continue;
		const StatusSite& site = *it->second;
		if (selection && (!contains(selection->services, status_service_key(service.site_id, service.code)) ||
							 !public_service(identity(service), site.name, site.self, visibility))) {
			continue;
		}
		const bool fresh = site.connected && !site.stale && service.checked_at && *service.checked_at <= now &&
			now - *service.checked_at <= snapshot.stale_after_ms && snapshot.generated_at <= now &&
			now - snapshot.generated_at <= snapshot.stale_after_ms;
		StatusService projected = service;
		//出所の project / repository は判定の入力で、公開するデータではない
		projected.project.reset();
		projected.repository.reset();
		if (!fresh) projected.state = Health::unknown;
		out.services.push_back(std::move(projected));
	}
	for (const auto& service : out.services) {
		if (service.state == Health::up) out.running.push_back(service);
	}
	return out;
}

StatusCandidates status_candidates(const StatusSnapshot& snapshot, const std::vector<std::string>& site_ids,
	const VisibilityPolicy& visibility) {
	StatusCandidates out;
	std::map<std::string, const StatusSite*> allowed;
	for (const auto& site : snapshot.sites) {
		if (!public_site(site.name, visibility)) continue;
		out.sites.push_back(CandidateSite{site.id, site.name});
		if (contains(site_ids, site.id)) allowed[site.id] = &site;
	}
	//同じ key は後のもので上書きし、順は最初に出た位置 (JS の Map と同じ)
	std::vector<CandidateService> services;
	std::map<std::string, std::size_t> index;
	for (const auto& service : snapshot.services) {
		const auto it = allowed.find(service.site_id);
		if (it == allowed.end() || !public_service(identity(service), it->second->name, it->second->self, visibility)) continue;
		CandidateService candidate{status_service_key(service.site_id, service.code), service.site_id, it->second->name,
			service.code, service.name};
		const auto found = index.find(candidate.key);
		if (found == index.end()) {
			index[candidate.key] = services.size();
			services.push_back(std::move(candidate));
		} else {
			services[found->second] = std::move(candidate);
		}
	}
	out.services = std::move(services);
	return out;
}

std::vector<StatusChange> status_changes(const std::optional<std::vector<StatusService>>& previous,
	const std::vector<StatusService>& next) {
	std::vector<StatusChange> out;
	if (!previous) return out;
	std::map<std::string, const StatusService*> old;
	for (const auto& service : *previous) old[status_service_key(service.site_id, service.code)] = &service;
	for (const auto& service : next) {
		const auto it = old.find(status_service_key(service.site_id, service.code));
		if (it == old.end() || it->second->state == service.state) continue;
		out.push_back(StatusChange{service.site_id, service.code, service.name, it->second->state, service.state});
	}
	return out;
}

} // namespace concordia::service_status
