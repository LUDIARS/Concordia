// Domain: http-interface
#include "http/gate_facts_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"

#include <lapilli/url.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

ServerResponse private_json(const Json& body) {
	auto response = json_response(200, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse show_facts(const GateFactsRouteDeps& deps) {
	if (!deps.facts) return error_response(503, "gate_facts_unavailable");
	try {
		return private_json(nexus::gate_facts_json(deps.facts()));
	} catch (const std::exception&) {
		//一部だけの答えは「旗が無い」と読まれるので、返さない
		if (deps.log) deps.log("nexus gate facts: 登録簿か設定を読めませんでした");
		return error_response(500, "gate_facts_unreadable");
	}
}

ServerResponse show_pr(const GateFactsRouteDeps& deps, const ServerRequest& request) {
	const auto text = lapilli::url::query_get(lapilli::url::parse_query(request.query), "pr");
	const auto reference = text ? nexus::parse_pr_reference(*text) : std::nullopt;
	if (!reference) return error_response(400, "invalid_pr");
	std::optional<std::string> status;
	try {
		if (deps.pr_status) status = deps.pr_status(*reference);
	} catch (const std::exception&) {
		//確かめられなかった (unknown)
	}
	return private_json(Json{{"schemaVersion", 1}, {"pr", reference->text}, {"state", nexus::pr_merge_state(status)}});
}

} // namespace

std::optional<ServerResponse> handle_gate_facts(const GateFactsRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const bool facts = request.path == "/v1/nexus/gate-facts";
	if (!facts && request.path != "/v1/nexus/pr-state") return std::nullopt;
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(caller.rejection);
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	return facts ? show_facts(deps) : show_pr(deps, request);
}

} // namespace concordia::http
