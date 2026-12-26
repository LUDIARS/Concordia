// Domain: http-interface
// 配備とリリースの知らせの受け口 (P7g)。説明は deploy_routes.hpp。
#include "http/deploy_routes.hpp"

#include "federation/protocol.hpp"
#include "http/zod_check.hpp"

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kServiceDeployedPath = "/v1/events/service-deployed";
constexpr std::string_view kReleasePublishedPath = "/v1/events/release-published";
constexpr std::string_view kPackageUpdatesPath = "/v1/events/package-updates";
constexpr std::string_view kNoticesPath = "/v1/notices";
//TS 版 (Hono) の本文に上限は無い。通知の本文 (notice は 2 万字まで) が収まる大きさで切る
constexpr std::size_t kBodyLimit = 512 * 1024;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

void log(const DeployRouteDeps& deps, const std::string& message) {
	if (deps.log) deps.log(message);
}

bool is_deploy_path(std::string_view path) {
	return path == kServiceDeployedPath || path == kReleasePublishedPath || path == kPackageUpdatesPath || path == kNoticesPath;
}

//サービスごとの鍵で受ける (interfaces の一覧で notices:write を確かめた後に来る)。だれの知らせかは、本文でなく鍵から決める
ServerResponse service_notice(const DeployRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!context.client && context.admin_actor != web_sso::AdminActor::Allowed) return error(401, "client_token_required");
	const auto body = zod::read_body(request, kBodyLimit);
	zod::Issues issues;
	std::optional<std::string> id;
	std::optional<std::string> text;
	if (!body.is_object()) {
		issues.form.push_back("Expected object, received " + zod::zod_type(body));
	} else {
		id = zod::check_string(body, "notice_id", true, true, 1, 200, issues);
		text = zod::check_string(body, "text", true, true, 1, 1800, issues);
	}
	if (!issues.empty()) return issues.response();
	using Kind = deploy::DeployNoticeRuntime::ServiceNotice;
	const auto sender = context.client.value_or(federation::kAdminTokenActor);
	try {
		const auto result = deps.runtime->service_notice(sender, context.client_name.empty() ? sender : context.client_name, *id, *text);
		if (result == Kind::Unconfigured) return error(503, "not_configured");
		return json(result == Kind::Duplicate ? 200 : 202, Json{{"ok", true}, {"duplicate", result == Kind::Duplicate}});
	} catch (const std::exception& e) {
		log(deps, "service notice was not delivered (" + sender + "): " + e.what());
		return error(502, "delivery_failed");
	}
}

//知らせの種類。知らせの道でなければ空
std::string notice_kind(std::string_view path) {
	if (path == kServiceDeployedPath) return deploy::kDeployedNotice;
	if (path == kReleasePublishedPath) return deploy::kReleaseNotice;
	return path == kPackageUpdatesPath ? deploy::kPackageNotice : "";
}

} // namespace

bool deploy_events_need_lane(const ServerRequest& request) { return request.method == "POST" && is_deploy_path(request.path); }

std::optional<ServerResponse> handle_deploy_events(const DeployRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto& path = request.path;
	if (!is_deploy_path(path)) return std::nullopt;
	if (request.method != "POST") return error(405, "method_not_allowed");
	if (!deps.enabled || deps.runtime == nullptr) return error(503, "deploy_notices_disabled");
	if (path == kNoticesPath) return service_notice(deps, request, context);
	try {
		const auto presented = lapilli::http::header_value(request.headers, "x-excubitor-token");
		if (!deploy::authorize_excubitor(presented, deps.runtime->dispatch_token(), deps.loopback_host, context.public_side)) {
			return error(401, "unauthorized");
		}
		const auto body = zod::read_body(request, kBodyLimit);
		const auto kind = notice_kind(path);
		if (!deploy::is_notice(kind, body)) return error(400, "invalid_body");
		if (kind == deploy::kPackageNotice && !deps.runtime->deploy_channel_configured()) return error(503, "not_configured");
		const auto answer = deps.desk != nullptr ? deps.desk->submit(kind, body) : deploy::run_notice(*deps.runtime, kind, body, deps.log);
		if (!answer) return json(202, Json{{"pending", true}});
		return json(answer->status, answer->body);
	} catch (const std::exception& e) {
		log(deps, "deploy event " + std::string(path) + " failed: " + e.what());
		return error(500, "internal_error");
	}
}

} // namespace concordia::http
