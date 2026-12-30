// Domain: http-interface
// 審査の掲示の運用の口 (P7i)。説明は test_forum_routes.hpp。
#include "http/test_forum_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/zod_check.hpp"

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kPurgeClosedPath = "/v1/discord/test-forum/purge-closed";
//TS 版 (Hono) の本文に上限は無い。受ける本文は鍵 1 つなので小さく切る
constexpr std::size_t kBodyLimit = 16 * 1024;
constexpr std::size_t kSubsidiaryIdMax = 100;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

struct PurgeRequest {
	std::optional<std::string> subsidiary_id;
};

//z.object({ subsidiary_id: z.string().min(1).max(100).nullable() }).strict()
std::optional<PurgeRequest> parse_purge(const Json& body) {
	if (!body.is_object() || body.size() != 1) return std::nullopt;
	const auto it = body.find("subsidiary_id");
	if (it == body.end()) return std::nullopt;
	if (it->is_null()) return PurgeRequest{};
	if (!it->is_string()) return std::nullopt;
	auto value = it->get<std::string>();
	const auto length = zod::js_length(value);
	if (length < 1 || length > kSubsidiaryIdMax) return std::nullopt;
	return PurgeRequest{std::move(value)};
}

} // namespace

std::optional<ServerResponse> handle_test_forum_admin(const TestForumRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path != kPurgeClosedPath) return std::nullopt;
	if (request.method != "POST") return error(405, "method_not_allowed");
	const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
	if (!context.viewer.is_admin && !local) return error(403, "loopback_only");
	if (!deps.enabled || !deps.request_purge) return error(503, "test_forum_disabled");
	const auto parsed = parse_purge(zod::read_body(request, kBodyLimit));
	if (!parsed) return error(400, "invalid_body");
	deps.request_purge(parsed->subsidiary_id);
	return json(202, Json{{"accepted", true}, {"subsidiary_id", parsed->subsidiary_id ? Json(*parsed->subsidiary_id) : Json(nullptr)}});
}

} // namespace concordia::http
