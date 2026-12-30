// Domain: http-interface
// @spec ワーカーが公開の 443 から管制へつなぐ道 / 3. 登録と失効
#include "http/worker_node_routes.hpp"

#include "http/admin_guard.hpp"

#include <utility>
#include <vector>

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kRoot = "/v1/admin/worker-nodes";

ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse assign(const WorkerNodeRouteDeps& deps, const std::string& worker, const std::string& text, const std::string& by) {
	const auto body = lapilli::json::try_parse(text);
	if (!body || !body->is_object() || body->size() != 1 || !body->contains("sites") || !body->at("sites").is_array()) return error_response(400, "invalid_body");
	std::set<std::string> sites;
	for (const auto& site : body->at("sites")) {
		if (!site.is_string() || !sites.insert(site.get<std::string>()).second) return error_response(400, "invalid_body");
	}
	const auto error = deps.assign(worker, sites, by);
	if (!error.empty()) return error_response(error == "invalid_name" || error == "invalid_sites" ? 400 : 409, error);
	return private_json(200, Json{{"ok", true}, {"workers", deps.list()}});
}

} // namespace

std::optional<ServerResponse> handle_worker_nodes(const WorkerNodeRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	if (!deps.list) return error_response(503, "worker_gate_disabled");
	const auto parts = path_segments(*rest);
	if (is_read(request)) {
		if (auto rejected = viewer_rejection(request, context)) return rejected;
		return parts.empty() ? private_json(200, Json{{"ok", true}, {"workers", deps.list()}}) : error_response(404, "not_found");
	}
	if (request.method != "POST" || parts.empty()) return error_response(405, "method_not_allowed");
	auto proof = human_proof(context);
	if (proof.rejection) return std::move(*proof.rejection);
	if (parts.size() == 2 && parts[1] == "assign") return assign(deps, parts[0], request.body, proof.principal);
	if (parts.size() == 2 && parts[1] == "unassign") return deps.unassign(parts[0]) ? private_json(200, Json{{"ok", true}}) : error_response(404, "worker_not_found");
	return error_response(404, "not_found");
}

} // namespace concordia::http
