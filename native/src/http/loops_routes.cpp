// Domain: http-interface
// @spec ワークフローのループの見える化 / 5. 口と画面
#include "http/loops_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "loops/definitions.hpp"
#include "loops/page.hpp"

#include <lapilli/url.hpp>

#include <utility>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/loops";

//連合の台帳 (/v1/federation/tasks) と同じ線引き
bool may_see_items(const ServerRequest& request, const RequestContext& context) {
	const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
	const bool assistant = context.assistant && context.assistant->reads_pages;
	return context.viewer.is_admin || context.client || assistant || local;
}

bool is_own(const LoopRouteDeps& deps, const RequestContext& context, const loops::Item& item) {
	if (item.site.empty() || !context.viewer.user_id) return false;
	const auto owner = deps.owners.find(item.site);
	return owner != deps.owners.end() && owner->second == *context.viewer.user_id;
}

ServerResponse private_json(const Json& body) {
	auto response = json_response(200, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse page() {
	ServerResponse response;
	response.status = 200;
	response.headers.emplace_back("content-type", "text/html; charset=utf-8");
	response.headers.emplace_back("cache-control", "no-store");
	response.headers.emplace_back("content-security-policy", loops::page_policy());
	response.headers.emplace_back("x-content-type-options", "nosniff");
	response.headers.emplace_back("referrer-policy", "same-origin");
	response.body = loops::page();
	return response;
}

ServerResponse list(const LoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto query = lapilli::url::parse_query(request.query);
	const auto view = lapilli::url::query_get(query, "view");
	loops::ListRequest wanted;
	wanted.may_see_items = may_see_items(request, context);
	if (view && *view != "items" && *view != "counts") return error_response(400, "invalid_view");
	if (view == "items" && !wanted.may_see_items) return error_response(403, "items_not_allowed");
	wanted.detail = view ? (*view == "items" ? loops::Detail::items : loops::Detail::counts) : (wanted.may_see_items ? loops::Detail::items : loops::Detail::counts);
	wanted.workflow = lapilli::url::query_get(query, "workflow");
	if (wanted.workflow && loops::find_workflow(*wanted.workflow) == nullptr) return error_response(400, "unknown_workflow");
	if (!wanted.may_see_items) wanted.own = [&](const loops::Item& item) { return is_own(deps, context, item); };
	wanted.now_ms = deps.now_ms();
	return private_json(loops::list_json(deps.snapshot(), wanted));
}

bool may_control(const ServerRequest& request, const RequestContext& context) {
	//書く側の操作なので、読む権限 (client・assistant) では足りない。管理者か公開側でない手元だけ
	const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
	return context.viewer.is_admin || local;
}

ServerResponse control(const LoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!deps.control) return error_response(503, "loops_control_unavailable");
	if (!may_control(request, context)) return error_response(403, "control_not_allowed");
	if (is_read(request)) return private_json(deps.control("state"));
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	std::string action;
	try {
		const auto body = lapilli::json::parse(request.body);
		if (!body.is_object() || !body.contains("action") || !body.at("action").is_string()) return error_response(400, "invalid_action");
		action = body.at("action").get<std::string>();
	} catch (const std::exception&) {
		return error_response(400, "invalid_action");
	}
	if (action != "pause" && action != "resume" && action != "advance") return error_response(400, "invalid_action");
	return private_json(deps.control(action));
}

ServerResponse show(const LoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const auto* workflow = parts.size() == 2 ? loops::find_workflow(parts[0]) : nullptr;
	if (workflow == nullptr || !workflow->loops) return error_response(404, "not_found");
	const auto snapshot = deps.snapshot();
	const auto* row = loops::find_run(snapshot, workflow->id, parts[1]);
	//見てよくない物は、あるかどうかも言わない
	if (row == nullptr || (!may_see_items(request, context) && !is_own(deps, context, row->item))) return error_response(404, "not_found");
	return private_json(loops::run_json(*workflow, *row, deps.history(*workflow, row->item), deps.now_ms()));
}

} // namespace

std::optional<ServerResponse> handle_loops(const LoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const bool screen = request.path == "/loops";
	const auto rest = path_below(request.path, kRoot);
	if (!screen && !rest) return std::nullopt;
	if (!deps.snapshot) return screen ? std::nullopt : std::optional(error_response(503, "loops_unavailable"));
	if (!screen && *rest == "control") return control(deps, request, context);
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	if (screen) return page();
	return rest->empty() ? list(deps, request, context) : show(deps, request, context, path_segments(*rest));
}

} // namespace concordia::http
