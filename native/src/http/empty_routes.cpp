// Domain: http-interface
#include "http/empty_routes.hpp"

#include "http/taskflow_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr double kDefaultListLimit = 200;
constexpr double kMaxListLimit = 500;
constexpr const char* kLocalOnly = "この操作は Concordia の自宅側 (loopback) からだけ使えます";

ServerResponse json(int status, const Json& body) { return ServerResponse::json(status, lapilli::json::stringify(body)); }

ServerResponse error(int status, const char* message) { return json(status, Json{{"error", message}}); }

ServerResponse no_store(ServerResponse response) {
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

//path が root なら空文字、root の下ならその残り、それ以外は nullopt
std::optional<std::string_view> below(std::string_view path, std::string_view root) {
	if (path == root) return std::string_view();
	if (path.size() > root.size() && path.substr(0, root.size()) == root && path[root.size()] == '/') return path.substr(root.size() + 1);
	return std::nullopt;
}

//db/list-limit.ts の toFiniteNumber (空文字は未指定)
std::optional<double> list_number(const ServerRequest& request, std::string_view name) {
	const auto raw = lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
	if (!raw || lapilli::text::js_trim(*raw).empty()) return std::nullopt;
	const auto number = js_number(*raw);
	return number && std::isfinite(*number) ? number : std::nullopt;
}

ServerResponse sessions(const ServerRequest& request, std::string_view rest) {
	if (!rest.empty()) return error(404, rest.find("/fs/") != std::string_view::npos ? "session not found" : "not_found");
	const auto limit = std::clamp(std::trunc(list_number(request, "limit").value_or(kDefaultListLimit)), 1.0, kMaxListLimit);
	//offset は上限が無い。整数に直せる範囲 (2^53) で止める
	const auto offset = std::clamp(std::trunc(list_number(request, "offset").value_or(0)), 0.0, 9007199254740992.0);
	return json(200, Json{{"sessions", Json::array()}, {"limit", static_cast<std::int64_t>(limit)}, {"offset", static_cast<std::int64_t>(offset)}});
}

ServerResponse instruction_history(const RequestContext& context) {
	if (context.public_side) return no_store(json(403, Json{{"error", Json{{"code", "local_only"}, {"message", kLocalOnly}}}}));
	return no_store(json(200, Json{{"data", Json{{"instructions", Json::array()}}}}));
}

} // namespace

std::optional<ServerResponse> handle_empty(const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (below(path, "/v1/io")) return no_store(error(503, "io_unconfigured"));
	if (request.method != "GET" && request.method != "HEAD") return std::nullopt;
	if (const auto rest = below(path, "/v1/sessions")) return sessions(request, *rest);
	if (const auto rest = below(path, "/v1/session-logs")) {
		if (!rest->empty()) return error(404, "no_session_logs_dir");
		return json(200, Json{{"root", nullptr}, {"total", 0}, {"total_matched", 0}, {"projects", Json::array()}, {"entries", Json::array()}});
	}
	if (path == "/v1/instructions/history") return instruction_history(context);
	if (const auto rest = below(path, "/v1/stat")) return rest->empty() ? json(200, Json{{"items", Json::array()}}) : error(404, "session not found");
	return std::nullopt;
}

} // namespace concordia::http
