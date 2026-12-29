// Domain: http-interface
#include "http/worker_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "http/session_run_routes.hpp"

#include <lapilli/text.hpp>

#include <utility>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

ServerResponse passed(ControlAnswer answer) {
	auto response = ServerResponse::json(answer.status, std::move(answer.body));
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse launcher(const WorkerRouteDeps& deps, const ServerRequest& request, const std::string& rest) {
	using session_runs::LauncherCall;
	const auto call = rest.empty() ? std::optional(LauncherCall::Reserved) : session_runs::parse_launcher_call(rest);
	if (!call || rest == session_runs::name_of(LauncherCall::Reserved)) return error_response(404, "not_found");
	if (rest.empty() ? request.method != "GET" : request.method != "POST") return error_response(405, "method_not_allowed");
	const auto site = request.header(kNexusSiteHeader);
	const auto token = bearer_key(request);
	if (!site || !token) return error_response(401, "unauthorized");
	return passed(deps.control->launcher(*call, lapilli::text::js_trim(*site), *token, request.body));
}

ServerResponse attempt(const WorkerRouteDeps& deps, const ServerRequest& request, const std::string& rest) {
	using session_runs::AttemptCall;
	const auto call = session_runs::parse_attempt_call(rest);
	if (!call) return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	//交換用の資格は、来た見出しでなく、いつもこの環境の物を付ける
	const auto proof = *call == AttemptCall::Claim ? deps.exchange_credential : bearer_key(request).value_or("");
	if (proof.empty()) return error_response(401, "unauthorized");
	return passed(deps.control->attempt(*call, proof, request.body));
}

} // namespace

ServerResponse handle_worker(const WorkerRouteDeps& deps, const ServerRequest& request) {
	if (!is_local_service(request)) return error_response(403, "local_service_only");
	if (request.path == "/health" || request.path == "/api/health" || request.path == "/v1/health") {
		return is_read(request) ? json_response(200, deps.health()) : error_response(405, "method_not_allowed");
	}
	if (const auto rest = path_below(request.path, "/v1/nexus/session-runs")) return launcher(deps, request, *rest);
	if (const auto rest = path_below(request.path, "/v1/session-runs/attempts")) return attempt(deps, request, *rest);
	return error_response(404, "not_found");
}

} // namespace concordia::http
