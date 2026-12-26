// Domain: http-interface
#include "http/service_status_routes.hpp"

#include "http/admin_guard.hpp"
#include "org/registry.hpp"
#include "service_status/projection.hpp"
#include "service_status/selection.hpp"

#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace ss = service_status;

namespace {

constexpr std::string_view kRoot = "/v1/service-status";

Json services_json(const std::vector<ss::StatusService>& services) {
	Json out = Json::array();
	for (const auto& s : services) {
		//元のプロジェクトとリポジトリは見せる範囲の判定にだけ使い、出さない
		out.push_back(Json{{"siteId", s.site_id}, {"code", s.code}, {"name", s.name}, {"project", nullptr}, {"repository", nullptr}, {"state", ss::health_name(s.state)},
			{"checkedAt", s.checked_at ? Json(*s.checked_at) : Json(nullptr)}});
	}
	return out;
}

Json projection_json(const ss::StatusProjection& projection) {
	Json sites = Json::array();
	for (const auto& s : projection.sites) sites.push_back(Json{{"id", s.id}, {"name", s.name}, {"self", s.self}, {"connected", s.connected}, {"stale", s.stale}});
	return Json{{"sites", std::move(sites)}, {"services", services_json(projection.services)}, {"running", services_json(projection.running)}};
}

Json candidates_json(const ss::StatusCandidates& candidates) {
	Json sites = Json::array();
	for (const auto& s : candidates.sites) sites.push_back(Json{{"id", s.id}, {"name", s.name}});
	Json services = Json::array();
	for (const auto& s : candidates.services) {
		services.push_back(Json{{"key", s.key}, {"siteId", s.site_id}, {"siteName", s.site_name}, {"code", s.code}, {"name", s.name}});
	}
	return Json{{"sites", std::move(sites)}, {"services", std::move(services)}};
}

template <class Rows, class Id>
bool all_known(const std::vector<std::string>& wanted, const Rows& rows, Id id) {
	return std::ranges::all_of(wanted, [&](const std::string& w) { return std::ranges::any_of(rows, [&](const auto& row) { return id(row) == w; }); });
}
bool sites_known(const std::vector<std::string>& sites, const ss::StatusCandidates& candidates) {
	return all_known(sites, candidates.sites, [](const ss::CandidateSite& s) { return s.id; });
}

ServerResponse invalid_selection() { return error_response(400, "invalid_status_selection"); }

ServerResponse candidates(const ServiceStatusRouteDeps& deps, const ServerRequest& request, const ss::StatusStore& store) {
	const auto query = lapilli::url::parse_query(request.query);
	auto sites = lapilli::url::query_get_all(query, "site");
	if (sites.empty() && lapilli::url::query_get(query, "selection") != "explicit") sites = ss::read_selection(store).sites;
	if (!ss::is_site_list(sites)) return invalid_selection();
	const auto found = ss::status_candidates(deps.read(), sites);
	return sites_known(sites, found) ? json_response(200, candidates_json(found)) : invalid_selection();
}

ServerResponse save(const ServiceStatusRouteDeps& deps, const ServerRequest& request, const ss::StatusStore& store) {
	const auto body = lapilli::json::try_parse(request.body);
	const auto selection = body ? ss::parse_selection(*body) : std::nullopt;
	if (!selection) return invalid_selection();
	const auto found = ss::status_candidates(deps.read(), selection->sites);
	if (!sites_known(selection->sites, found) || !all_known(selection->services, found.services, [](const ss::CandidateService& s) { return s.key; })) return invalid_selection();
	ss::write_selection(store, *selection);
	return json_response(200, Json{{"selection", ss::selection_json(ss::read_selection(store))}});
}

std::optional<ServerResponse> answer(const ServiceStatusRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (parts.empty()) return is_read(request) ? std::optional(json_response(200, projection_json(ss::project_status(deps.read(), std::nullopt, deps.now())))) : std::nullopt;
	if (parts.size() != 3 || parts[0] != "subsidiaries") return std::nullopt;
	if (!org::find_subsidiary(*deps.store, parts[1])) return error_response(404, "subsidiary_not_found");
	const auto store = ss::subsidiary_store(deps.config, parts[1]);
	if (parts[2] == "settings" && request.method == "PUT") return save(deps, request, store);
	if (!is_read(request)) return std::nullopt;
	if (parts[2] == "settings") return json_response(200, Json{{"selection", ss::selection_json(ss::read_selection(store))}});
	if (parts[2] == "candidates") return candidates(deps, request, store);
	if (parts[2] == "status") return json_response(200, projection_json(ss::project_status(deps.read(), ss::read_selection(store), deps.now())));
	return std::nullopt;
}

} // namespace

std::optional<ServerResponse> handle_service_status(const ServiceStatusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
	if (auto refused = admin_rejection(request, context)) return refused;
	if (!deps.store || !deps.read || !deps.config.get) return error_response(503, "org_registry_unavailable");
	if (!is_read(request) && !deps.write_enabled) return error_response(503, "org_write_disabled");
	try {
		return answer(deps, request, path_segments(*rest));
	} catch (const std::exception&) {
		return error_response(503, "service_status_unavailable");
	}
}

bool service_status_needs_lane(const ServerRequest& request) { return request.path == kRoot || request.path.starts_with(std::string(kRoot) + "/"); }

} // namespace concordia::http
