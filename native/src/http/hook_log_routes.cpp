// Domain: http-interface
#include "http/hook_log_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "http/taskflow_routes.hpp"
#include "nexus/visibility.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

ServerResponse receive(const HookLogRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	if (!deps.enabled) return error_response(503, "nexus_hook_log_disabled");
	if (!deps.store) return error_response(503, "nexus_hook_log_unavailable");
	const auto now = deps.now_ms();
	const auto parsed = nexus::parse_hook_report(request.body, now);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto result = deps.store->apply(*caller.site_id, *parsed.value, now);
	return json_response(200, Json{{"ok", true}, {"accepted", result.accepted}, {"ignored", result.ignored}});
}

ServerResponse audit(const HookLogRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!deps.store) return error_response(503, "nexus_hook_log_unavailable");
	const auto query = lapilli::url::parse_query(request.query);
	//知らない値は絞り込まない (TS 版と同じ)
	const auto one_of = [&](const char* key, std::initializer_list<std::string_view> values) -> std::optional<std::string> {
		auto value = lapilli::url::query_get(query, key);
		return value && std::find(values.begin(), values.end(), *value) != values.end() ? value : std::nullopt;
	};
	nexus::HookQuery wanted;
	wanted.sites = nexus::visible_sites(deps.owners, context.viewer);
	wanted.run_id = lapilli::url::query_get(query, "session_id");
	if (wanted.run_id && wanted.run_id->empty()) wanted.run_id.reset();
	wanted.decision = one_of("decision", {"allow", "deny", "warn"});
	wanted.event = one_of("event", {"inject", "gate", "block", "start_prompt", "override"});
	const auto limit = js_number(lapilli::url::query_get(query, "limit").value_or("100"));
	wanted.limit = limit && std::isfinite(*limit) ? static_cast<std::int64_t>(std::clamp(*limit, 1.0, 1000.0)) : 100;
	const auto now = deps.now_ms();
	auto response = json_response(200, Json{{"audit", deps.store->recent(wanted, now)}, {"summary", deps.store->summary(wanted.sites, now)}});
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

} // namespace

std::optional<ServerResponse> handle_hook_log(const HookLogRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path == "/v1/nexus/hooks") return request.method == "POST" ? receive(deps, request, context) : error_response(405, "method_not_allowed");
	if (request.path == "/v1/harness/audit" && is_read(request)) return audit(deps, request, context);
	return std::nullopt;
}

} // namespace concordia::http
