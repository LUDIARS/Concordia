// Domain: http-interface
// @spec 離れた所の Revisor への審査の取り次ぎ / 5. 管制の口
#include "http/review_order_routes.hpp"

#include "http/admin_guard.hpp"

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kStates = "/v1/admin/service-states";
constexpr std::string_view kOrders = "/v1/admin/review-orders";

ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

} // namespace

std::optional<ServerResponse> handle_review_orders(const ReviewOrderRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const bool states = request.path == kStates;
	const auto rest = path_below(request.path, kOrders);
	if (!states && !rest) return std::nullopt;
	if (is_read(request)) {
		//相手を確かめてから、動いているかを言う
		if (auto rejected = viewer_rejection(request, context)) return rejected;
		if (states) return deps.states ? private_json(200, Json{{"ok", true}, {"sources", deps.states()}}) : error_response(503, "state_not_kept");
		if (deps.ledger == nullptr) return error_response(503, "review_not_open");
		const auto parts = path_segments(*rest);
		if (parts.empty()) return private_json(200, Json{{"ok", true}, {"orders", deps.ledger->list()}});
		const auto order = parts.size() == 1 ? deps.ledger->find(parts[0]) : std::nullopt;
		return order ? private_json(200, Json{{"ok", true}, {"order", *order}}) : error_response(404, "order_not_found");
	}
	if (request.method != "POST" || states || !rest->empty()) return error_response(405, "method_not_allowed");
	const auto person = human_proof(context);
	if (person.rejection) return person.rejection;
	if (deps.ledger == nullptr) return error_response(503, "review_not_open");
	const auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) return error_response(400, "invalid_body");
	const auto answer = deps.ledger->order(*body, person.principal);
	return private_json(answer.status, answer.body);
}

} // namespace concordia::http
