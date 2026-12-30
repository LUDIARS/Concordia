// Domain: http-interface
// @spec 各自の Nexus の設定を Cc で認める (v1)
#include "http/nexus_settings_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "nexus/visibility.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <utility>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/nexus/settings";
constexpr std::size_t kDecisionLimit = 4 * 1024;

ServerResponse reply(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

//公開ホストの SSO を通った、その拠点の持ち主本人か。管理者の印だけでは持ち主にならない
bool is_owner(const NexusSettingsRouteDeps& deps, const RequestContext& context, const std::string& site_id) {
	if (context.client || context.assistant || !context.web_identity) return false;
	const auto owner = deps.owners.find(site_id);
	return owner != deps.owners.end() && !owner->second.empty() && context.web_identity->user_id == owner->second;
}

//Cookie だけで動く口なので、別のサイトからの送信を断る
bool same_origin(const ServerRequest& request) {
	const auto host = request.header("host");
	return host && request.header("sec-fetch-site") == std::optional<std::string>("same-origin") && request.header("origin") == "https://" + *host;
}

bool is_json_request(const ServerRequest& request) {
	const auto type = lapilli::text::js_trim(lapilli::text::ascii_lower(request.header("content-type").value_or("")));
	return type == "application/json" || type.starts_with("application/json;");
}

Json site_json(const NexusSettingsRouteDeps& deps, const RequestContext& context, const nexus::SiteSettings& site) {
	auto out = deps.approval->view_json(site);
	out["canDecide"] = deps.enabled && is_owner(deps, context, site.site_id);
	return out;
}

ServerResponse receive(const NexusSettingsRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	return take_settings(deps, *caller.site_id, request.body);
}

ServerResponse list(const NexusSettingsRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!context.viewer.user_id) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
	}
	if (!deps.approval) return error_response(503, "nexus_settings_unavailable");
	const auto visible = nexus::visible_sites(deps.owners, context.viewer);
	Json sites = Json::array();
	for (const auto& site : deps.approval->list()) {
		if (!visible || std::find(visible->begin(), visible->end(), site.site_id) != visible->end()) sites.push_back(site_json(deps, context, site));
	}
	return reply(200, Json{{"enabled", deps.enabled}, {"sites", std::move(sites)}});
}

ServerResponse revoke(const NexusSettingsRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& site_id) {
	if (!(is_owner(deps, context, site_id) && same_origin(request))) {
		if (auto rejected = human_proof(context).rejection) return std::move(*rejected);
	}
	const auto site = deps.approval->revoke(site_id);
	return site ? reply(200, Json{{"ok", true}, {"site", site_json(deps, context, *site)}}) : error_response(404, "site_not_found");
}

ServerResponse decide(const NexusSettingsRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& site_id, nexus::SettingsApproval::Action action) {
	if (!is_owner(deps, context, site_id)) return error_response(403, "owner_only");
	if (!same_origin(request)) return json_response(403, Json{{"error", "owner_only"}, {"detail", "同じオリジンの Web 画面から送信してください。"}});
	if (!is_json_request(request)) return error_response(415, "unsupported_media_type");
	if (request.body.size() > kDecisionLimit) return error_response(413, "too_large");
	const auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object() || body->size() != 1 || !body->contains("requestId") || !body->at("requestId").is_string()) return error_response(400, "invalid_body");
	const auto outcome = deps.approval->decide(site_id, body->at("requestId").get<std::string>(), action, context.web_identity->user_id);
	const auto site = outcome.site ? site_json(deps, context, *outcome.site) : Json(nullptr);
	return outcome.done ? reply(200, Json{{"ok", true}, {"site", site}}) : reply(409, Json{{"error", "request_changed"}, {"site", site}});
}

} // namespace

ServerResponse take_settings(const NexusSettingsRouteDeps& deps, const std::string& site_id, const std::string& body) {
	if (!deps.enabled) return error_response(503, "nexus_settings_disabled");
	if (!deps.approval) return error_response(503, "nexus_settings_unavailable");
	const auto parsed = nexus::parse_settings_report(body);
	if (!parsed.value) return invalid_report(parsed.error);
	return json_response(200, deps.approval->receive(site_id, *parsed.value));
}

std::optional<ServerResponse> handle_nexus_settings(const NexusSettingsRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	if (rest->empty()) {
		if (request.method == "POST") return receive(deps, request, context);
		return is_read(request) ? list(deps, request, context) : error_response(405, "method_not_allowed");
	}
	const auto parts = path_segments(*rest);
	const bool known = parts.size() == 2 && (parts[1] == "approve" || parts[1] == "decline" || parts[1] == "revoke");
	if (!known) return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	if (!deps.enabled) return error_response(503, "nexus_settings_disabled");
	if (!deps.approval) return error_response(503, "nexus_settings_unavailable");
	if (parts[1] == "revoke") return revoke(deps, request, context, parts[0]);
	return decide(deps, request, context, parts[0], parts[1] == "approve" ? nexus::SettingsApproval::Action::Approve : nexus::SettingsApproval::Action::Decline);
}

} // namespace concordia::http
