// Domain: http-interface
#include "http/interface_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/staff_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kAdmin = "/v1/admin/interface-clients";
constexpr std::string_view kSelf = "/v1/interfaces/self";
constexpr std::size_t kBodyLimit = 16 * 1024;

const zod::Type& create_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(60)},
		{"grants", zod::array(zod::string().refine([](const Json& value) { return interfaces::is_grant(value.get<std::string>()); }, "unknown grant"), 1, 100)},
		{"owner_user_id", zod::string().trim().min(1).max(200).optional()}}).strict();
	return kSchema;
}

std::int64_t limit_of(const ServerRequest& request) {
	const auto raw = lapilli::url::query_get(lapilli::url::parse_query(request.query), "limit").value_or("100");
	const bool digits = !raw.empty() && raw.size() < 6 && std::all_of(raw.begin(), raw.end(), [](char c) { return c >= '0' && c <= '9'; });
	return digits ? std::clamp<std::int64_t>(shared::require_integer<long long>(raw), 1, 500) : 100;
}

ServerResponse admin(const InterfaceRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (!deps.store) return error_response(503, "interfaces_unavailable");
	if (parts.empty() && is_read(request)) return json_response(200, Json{{"clients", deps.store->list()}, {"groups", interfaces::groups()}, {"enabled", deps.enabled}});
	if (parts.size() == 1 && parts[0] == "calls" && is_read(request)) return json_response(200, Json{{"calls", deps.store->calls(limit_of(request))}});
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	if (!deps.enabled) return error_response(503, "interfaces_disabled");
	if (parts.empty()) {
		const auto body = create_schema().parse(zod::read_body(request, kBodyLimit));
		if (!body.ok()) return body.invalid_body_response();
		std::vector<std::string> grants;
		for (const auto& grant : body.value->at("grants")) grants.push_back(grant.get<std::string>());
		const auto issued = deps.store->create(body.value->at("name").get<std::string>(), grants, org::text_of(*body.value, "owner_user_id"));
		return json_response(201, Json{{"client", issued.client}, {"token", issued.token}});
	}
	if (parts.size() == 2 && parts[1] == "revoke") {
		return deps.store->revoke(parts[0]) ? json_response(200, Json{{"ok", true}}) : error_response(404, "not_found");
	}
	return error_response(404, "not_found");
}

ServerResponse self(const interfaces::Client& client) {
	Json operations = Json::array();
	for (const auto& operation : interfaces::catalog()) {
		if (client.allows(operation)) operations.push_back(operation.name());
	}
	return json_response(200, Json{{"name", client.name}, {"grants", client.grants}, {"operations", operations}});
}

Json assistant_operations() {
	Json out = Json::array();
	for (const auto& operation : interfaces::catalog()) {
		if (interfaces::offered_to_assistant(operation)) out.push_back(operation.name());
	}
	return out;
}

} // namespace

std::optional<ServerResponse> handle_interfaces(const InterfaceRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kAdmin);
	if (!rest) return request.path == kSelf ? std::optional(error_response(401, "client_token_required")) : std::nullopt;
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
	auto response = admin(deps, request, path_segments(*rest));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

std::optional<ServerResponse> pass_client(const InterfaceRouteDeps& deps, const ServerRequest& request, const RequestContext& context,
	const std::function<ServerResponse(const RequestContext&)>& next) {
	const auto token = request.header(kClientTokenHeader);
	if (!token) return std::nullopt;
	//公開側には、鍵が正しいかどうかも明かさない
	if (context.public_side) return error_response(403, "not_public");
	if (!federation::is_allowed_federation_remote(request.remote_address)) return error_response(403, "remote_not_allowed");
	if (!deps.enabled || !deps.store) return error_response(503, "interfaces_disabled");
	const auto client = deps.store->verify(lapilli::text::js_trim(*token));
	if (!client) return error_response(401, "invalid_client_token");
	if (request.path == kSelf) return is_read(request) ? self(*client) : error_response(405, "method_not_allowed");
	const auto* operation = interfaces::match_operation(request);
	if (operation == nullptr) return error_response(403, "operation_not_listed");
	if (operation->level == interfaces::Level::Human || !operation->web_only.empty()) return json_response(403, Json{{"error", "human_only"}, {"operation", operation->name()}});
	if (!client->allows(*operation)) {
		return json_response(403, Json{{"error", "grant_missing"}, {"operation", operation->name()}, {"grant", operation->group + ":" + interfaces::level_name(operation->level)}});
	}
	//持ち主や管理者としては扱わない。管理トークンが一緒に付いていても、鍵の権限だけで決める
	RequestContext inside;
	inside.client = client->id;
	inside.client_name = client->name;
	inside.client_grants = client->grants;
	inside.viewer.user_id = client->owner_user_id;
	inside.admin_actor = operation->level == interfaces::Level::Write ? web_sso::AdminActor::Allowed : web_sso::AdminActor::Missing;
	auto response = next(inside);
	if (operation->level == interfaces::Level::Write) {
		try {
			deps.store->record_call(client->id, operation->name(), response.status);
		} catch (const std::exception& error) {
			if (deps.log) deps.log(std::string("interfaces: call log failed: ") + error.what());
		}
	}
	return response;
}

interfaces::AssistantScope assistant_scope(const ServerRequest& request, const RequestContext& context) {
	return {context.viewer.user_id.value_or(""), context.public_side, !viewer_rejection(request, context)};
}

std::optional<ServerResponse> pass_assistant(const InterfaceRouteDeps& deps, const ServerRequest& request, const RequestContext& context,
	const std::function<ServerResponse(const ServerRequest&, const RequestContext&)>& next) {
	const auto token = request.header(kAssistantTokenHeader);
	if (!token) return std::nullopt;
	if (context.public_side) return error_response(403, "not_public");
	if (!federation::is_allowed_federation_remote(request.remote_address)) return error_response(403, "remote_not_allowed");
	if (!deps.passes) return error_response(503, "assistant_chat_disabled");
	const auto scope = deps.passes->find(lapilli::text::js_trim(*token));
	if (!scope) return error_response(401, "invalid_assistant_token");
	if (request.path == kSelf) return is_read(request) ? json_response(200, Json{{"name", kAssistantName}, {"operations", assistant_operations()}}) : error_response(405, "method_not_allowed");
	const auto* operation = interfaces::match_operation(request);
	if (operation == nullptr) return error_response(403, "operation_not_listed");
	if (operation->level == interfaces::Level::Human || !operation->web_only.empty()) return json_response(403, Json{{"error", "human_only"}, {"operation", operation->name()}});
	if (!interfaces::offered_to_assistant(*operation)) return json_response(403, Json{{"error", "not_for_assistant"}, {"operation", operation->name()}});
	ServerRequest inner;
	inner.method = request.method;
	inner.target = request.target;
	inner.path = request.path;
	inner.query = request.query;
	inner.body = request.body;
	if (!request.body.empty()) inner.headers.emplace_back("content-type", "application/json");
	inner.remote_address = kAssistantName;	//番地ではないので、loopback と tailnet の信用は効かない
	RequestContext inside;
	inside.viewer.user_id = scope->user_id;
	inside.public_side = scope->public_side;
	inside.admin_actor = web_sso::AdminActor::Missing;
	inside.assistant = AssistantActor{scope->reads_pages};
	return next(inner, inside);
}

} // namespace concordia::http
