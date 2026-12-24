// Domain: http-interface
#include "http/web_push_routes.hpp"

#include "http/zod_check.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/push";
constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const std::string& message) {
	Json body = Json::object();
	body["error"] = message;
	return json(status, body);
}

std::string lower(std::string text) {
	for (auto& c : text) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return text;
}

//TS 版 rejectUnsafeSubscriptionMutation と同じ
std::optional<ServerResponse> reject_unsafe_mutation(const ServerRequest& request) {
	const auto type = request.header("content-type");
	std::string media = type ? *type : std::string();
	media = lower(lapilli::text::js_trim(media.substr(0, media.find(';'))));
	if (!type || media != "application/json") return error(415, "application/json required");
	if (const auto site = request.header("sec-fetch-site")) {
		const auto value = lower(*site);
		if (!value.empty() && value != "same-origin") return error(403, "cross-origin subscription changes are forbidden");
	}
	return std::nullopt;
}

ServerResponse ok() {
	Json body = Json::object();
	body["ok"] = true;
	return json(200, body);
}

} // namespace

std::optional<ServerResponse> handle_web_push(const WebPushRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	if (deps.repo == nullptr) return error(503, "web_push_unavailable");
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == "/v1/push/vapid-public-key" && read) {
		Json body = Json::object();
		body["public_key"] = deps.public_key;
		return json(200, body);
	}
	if (path != "/v1/push/subscriptions" || (request.method != "POST" && request.method != "DELETE")) return error(404, "not_found");
	if (auto rejected = reject_unsafe_mutation(request)) return std::move(*rejected);
	const Json body = zod::read_body(request, kBodyLimit);
	try {
		if (request.method == "POST") {
			auto parsed = web_push::parse_subscribe(body, deps.policy);
			if (!parsed.input) return error(400, parsed.error);
			parsed.input->user_id = context.viewer.user_id;
			deps.repo->upsert(*parsed.input, deps.now_seconds());
			return ok();
		}
		auto parsed = web_push::parse_unsubscribe(body, deps.policy);
		if (!parsed.input) return error(400, parsed.error);
		deps.repo->remove(parsed.input->endpoint, parsed.input->client_id);
		return ok();
	} catch (const std::exception&) {
		//DB の文言などは返さない
		return error(500, "internal_error");
	}
}

} // namespace concordia::http
