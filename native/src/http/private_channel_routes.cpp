// Domain: http-interface
#include "http/private_channel_routes.hpp"

#include "http/admin_guard.hpp"

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

std::optional<ServerResponse> handle_private_channels(const PrivateChannelRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/discord/private-channels");
	if (!rest) return std::nullopt;
	const auto parts = path_segments(*rest);
	const bool creates = parts.empty() && request.method == "POST";
	if (!creates && !(parts.size() == 1 && is_read(request))) return std::nullopt;
	if (auto rejected = creates ? admin_rejection(request, context) : viewer_rejection(request, context)) return rejected;
	if (deps.rooms == nullptr) return error_response(503, "private_channels_disabled");
	if (!creates) {
		const auto view = deps.rooms->view(parts[0]);
		return view ? json_response(200, *view) : error_response(404, "private_channel_not_found");
	}
	const auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) return error_response(400, "invalid_body");
	const auto result = deps.rooms->request(*body, deps.default_viewer ? deps.default_viewer() : std::nullopt);
	if (!result.error.empty()) return error_response(400, result.error);
	if (result.created && deps.requested) deps.requested();
	return json_response(result.created ? 202 : 200, result.view);
}

} // namespace concordia::http
