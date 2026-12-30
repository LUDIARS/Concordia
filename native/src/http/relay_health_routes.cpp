// Domain: http-interface
#include "http/relay_health_routes.hpp"

#include "http/admin_guard.hpp"

namespace concordia::http {

std::optional<lapilli::http::ServerResponse> handle_relay_health(const RelayHealthRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context) {
	if (request.path != "/v1/discord/relay-health") return std::nullopt;
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	if (auto rejected = viewer_rejection(request, context)) return rejected;
	if (!deps.snapshot) return error_response(503, "relay_health_unavailable");
	auto response = json_response(200, deps.snapshot());
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

} // namespace concordia::http
