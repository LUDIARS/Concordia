// Domain: http-interface
#include "http/access.hpp"

#include "http/login_door.hpp"
#include "web_sso/admin_actor.hpp"
#include "web_sso/gate.hpp"
#include "web_sso/policy.hpp"

#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

web_sso::HeaderReader reader_of(const ServerRequest& request) {
	return [&request](std::string_view name) { return request.header(name); };
}

} // namespace

Access::Access(AccessOptions options) : options_(std::move(options)) {}

bool Access::needs_lane(const ServerRequest& request) const {
	return options_.sso && web_sso::is_public_request(options_.sso->public_host, reader_of(request));
}

AccessResult Access::resolve(const ServerRequest& request, bool allow_login) const {
	const auto header = reader_of(request);
	AccessResult result;
	if (options_.sso && needs_lane(request) && request.method == "POST" && request.path == kGithubWebhookPath) {
		//GitHub は SSO を通れない。口の側が署名で確かめる (http/github_routes.cpp)。見る人も管理者も付けない
		result.context.public_side = true;
		return result;
	}
	if (options_.sso) {
		web_sso::GateOptions gate;
		gate.public_host = options_.sso->public_host;
		gate.project_key = options_.sso->project_key;
		gate.client = options_.client;
		gate.allow_login = allow_login;
		gate.now = options_.now;
		auto decision = options_.sso->auto_link ? web_sso::decide_linked_access(header, gate.public_host, *options_.client) : web_sso::decide_access(header, gate);
		if (decision.kind == web_sso::GateDecision::Kind::Deny) {
			auto response = options_.sso->auto_link && decision.status == 401 ? send_to_login(request, gate.public_host, decision.reason)
																	  : ServerResponse::text(decision.status, decision.reason);
			lapilli::http::set_header(response.headers, "cache-control", "no-store");
			if (decision.set_cookie) response.headers.emplace_back("set-cookie", *decision.set_cookie);
			result.denied = std::move(response);
			result.context.public_side = true;
			return result;
		}
		if (decision.kind == web_sso::GateDecision::Kind::Allow) {
			result.context.public_side = true;
			if (options_.sso->auto_link && decision.session->organization_role == "cc:screen:fronts") {
                // A page-only session never reaches general routes, admin token logic, upgrades, or data APIs.
                const bool get = request.method == "GET" && !request.upgrade && request.query.empty() &&
                    request.header("host") == gate.public_host && !request.header(web_sso::kAdminTokenHeader);
                if (get && request.path == "/fronts" && request.target == request.path) {
                    result.context.web_identity = *decision.session;
                    return result;
                }
                const bool post_join = request.method == "POST" && !request.upgrade && request.query.empty() &&
                    request.header("host") == gate.public_host && !request.header(web_sso::kAdminTokenHeader) &&
                    request.header("origin") == "https://" + gate.public_host && request.header("sec-fetch-site") == "same-origin" &&
                    request.header("content-type") == "application/json";
                const auto unique_headers = [&] {
                    for (const auto* field : {"host","cookie","origin","sec-fetch-site","content-type"}) {
                        bool found = false;
                        for (const auto& header_field : request.headers) {
                            if (!lapilli::text::ascii_iequals(field, header_field.first)) continue;
                            if (found) return false;
                            found = true;
                        }
                    }
                    return true;
                };
                if ((get || post_join) && request.target == "/joins" && request.path == request.target && unique_headers() &&
                    !request.header("authorization") && options_.join_view && options_.join_view(*decision.session)) {
                    result.context.web_identity = *decision.session;
                    result.context.web_identity->organization_role = "cc:screen:joins";
                    return result;
                }
                auto response = ServerResponse::text(get && request.target == "/" ? 303 : 403, "");
                if (response.status == 303) response.headers.emplace_back("location", "/fronts");
                response.headers.emplace_back("cache-control", "no-store");
                result.denied = std::move(response);
                return result;
            }
            result.context.viewer.user_id = decision.session->user_id;
			result.context.viewer.is_admin = web_sso::role_allowed(decision.session->organization_role);
			result.context.web_identity = *decision.session;
			result.set_cookie = std::move(decision.set_cookie);
		}
	} else {
		//公開ホストを有効にしていなくても、トンネル由来の要求は公開側として扱う (loopback 限りの口を開けない)
		result.context.public_side = web_sso::has_tunnel_headers(header);
	}
	//管理の更新の口は TS 版の adminActorGuard と同じく、入口を通った後でトークンだけを見る
	result.context.admin_actor = admin_actor(request);
	if (result.context.admin_actor == web_sso::AdminActor::Allowed) result.context.viewer.is_admin = true;
	return result;
}

web_sso::AdminActor Access::admin_actor(const ServerRequest& request) const {
	const auto presented = request.header(web_sso::kAdminTokenHeader);
	return web_sso::decide_admin_actor(presented ? std::optional<std::string>(lapilli::text::js_trim(*presented)) : std::nullopt, options_.admin_token);
}

ServerResponse answer(const Access& access,
	const std::function<ServerResponse(const ServerRequest&, const RequestContext&)>& handle, const ServerRequest& request) {
	auto result = access.resolve(request);
	if (result.denied) return std::move(*result.denied);
	auto response = handle(request, result.context);
	if (result.set_cookie) response.headers.emplace_back("set-cookie", *result.set_cookie);
	return response;
}

} // namespace concordia::http
