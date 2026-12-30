// Domain: http-interface
#include "http/work_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"

#include <lapilli/url.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

ServerResponse receive(const WorkRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	if (!deps.enabled) return error_response(503, "nexus_work_disabled");
	if (!deps.view.store) return error_response(503, "nexus_work_unavailable");
	const auto now = deps.view.now_ms();
	const auto parsed = nexus::parse_work_report(request.body, now);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto result = deps.view.store->apply(*caller.site_id, *parsed.value, now);
	return json_response(200, Json{{"ok", true}, {"accepted", result.accepted}, {"ignored", result.ignored}, {"removed", result.removed}});
}

ServerResponse view(const WorkRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	//件数だけでも、名乗った人とこの機械の画面にだけ見せる
	if (!context.viewer.user_id) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
	}
	if (!deps.view.store) return error_response(503, "nexus_work_unavailable");
	Json body;
	if (request.path == "/v1/work/repos") {
		body = nexus::work_repos_json(deps.view, context.viewer);
	} else {
		const auto scope = lapilli::url::query_get(lapilli::url::parse_query(request.query), "scope").value_or("mine");
		if (scope != "mine" && scope != "org") return error_response(400, "invalid_scope");
		body = scope == "mine" ? nexus::own_work_json(deps.view, context.viewer) : nexus::org_work_json(deps.view, context.viewer);
	}
	auto response = json_response(200, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

} // namespace

std::optional<ServerResponse> handle_work(const WorkRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const bool nexus = request.path == "/v1/nexus/work";
	if (!nexus && request.path != "/v1/work/repos") return std::nullopt;
	if (is_read(request)) return view(deps, request, context);
	if (nexus && request.method == "POST") return receive(deps, request, context);
	return error_response(405, "method_not_allowed");
}

} // namespace concordia::http
