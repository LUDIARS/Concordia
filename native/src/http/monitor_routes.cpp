// Domain: http-interface
#include "http/monitor_routes.hpp"

#include "checkouts/lock.hpp"
#include "http/taskflow_routes.hpp"
#include "nexus/session_view.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kMonitor = "/v1/monitor";
constexpr std::string_view kSessionSeries = "/v1/monitor/metrics/session/";
constexpr std::string_view kMachines = "/v1/machines";
constexpr std::string_view kControlSessions = "/v1/control/sessions";

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* message) { return json(status, Json{{"error", message}}); }

std::optional<std::string> query(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}

std::string query_trimmed(const ServerRequest& request, std::string_view name) {
	return lapilli::text::js_trim(query(request, name).value_or(""));
}

ServerResponse conflicts(const MonitorRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	nexus::ConflictQuery wanted;
	wanted.repo = query_trimmed(request, "repo");
	if (wanted.repo.empty()) return error(400, "repo query param required");
	if (auto branch = query_trimmed(request, "branch"); !branch.empty()) wanted.branch = std::move(branch);
	wanted.exclude_session = query_trimmed(request, "exclude_session");
	const auto key = checkouts::normalize_repo_key(wanted.repo);
	for (const auto& root : deps.workspace_roots ? deps.workspace_roots() : std::vector<std::string>{}) {
		if (!root.empty() && checkouts::normalize_repo_key(root) == key) wanted.workspace_root = true;
	}
	return json(200, nexus::conflicts_json(nexus::visible_sessions(*deps.observations, deps.owners, context.viewer, deps.now_ms()), wanted));
}

ServerResponse session_series(const ServerRequest& request) {
	const auto id = request.path.substr(kSessionSeries.size());
	if (id.empty() || id.find('/') != std::string::npos) return error(404, "not_found");
	const auto raw = query(request, "window_min");
	const auto minutes = raw ? js_number(*raw) : std::optional<double>(120);
	Json window = nullptr;
	if (minutes) {
		const double clamped = std::max(1.0, std::min(1440.0, *minutes));
		window = clamped == std::floor(clamped) ? Json(static_cast<std::int64_t>(clamped)) : Json(clamped);
	}
	return json(200, Json{{"session_id", lapilli::url::decode_uri_component(id).value_or(id)}, {"window_min", std::move(window)}, {"series", Json::array()}});
}

} // namespace

std::optional<ServerResponse> handle_monitor(const MonitorRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	const bool control = path == kControlSessions;
	const bool under_monitor = path == kMonitor || (path.size() > kMonitor.size() && path.substr(0, kMonitor.size()) == kMonitor && path[kMonitor.size()] == '/');
	const bool machines = path == kMachines;
	if (!control && !under_monitor && !machines) return std::nullopt;
	if (request.method != "GET" && request.method != "HEAD") return error(405, "method_not_allowed");
	if (path == "/v1/monitor/metrics") return json(200, Json{{"snapshot", nullptr}});
	if (path.substr(0, kSessionSeries.size()) == kSessionSeries) return session_series(request);
	if (!control && !machines && path != kMonitor && path != "/v1/monitor/conflicts") return error(404, "not_found");
	if (control && !deps.accepts_observations) return error(409, "control_disabled");
	if (!deps.observations) return error(503, "nexus_unavailable");
	if (path == "/v1/monitor/conflicts") return conflicts(deps, request, context);
	const auto sessions = nexus::visible_sessions(*deps.observations, deps.owners, context.viewer, deps.now_ms());
	if (machines) {
		auto sites = deps.sites ? deps.sites() : std::vector<nexus::MachineSite>{};
		std::erase_if(sites, [&](const nexus::MachineSite& site) { return !hub::can_see(context.viewer, nexus::owner_for(deps.owners, site.site_id)); });
		return json(200, nexus::machines_json(sites, sessions, *deps.observations, deps.now_ms()));
	}
	if (!control) return json(200, nexus::monitor_json(sessions));
	auto response = json(200, Json{{"items", nexus::control_sessions_json(sessions)}});
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

} // namespace concordia::http
