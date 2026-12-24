// Domain: http-interface
#include "http/actio_chat_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_schema.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 200000;
constexpr int kMaxRunning = 4;

const zod::Type& request_schema() {
	static const zod::Type kSchema = zod::object({{"teamId", zod::string().min(1).max(200)}, {"platform", zod::enumeration({"discord", "slack"})},
		{"workspaceId", zod::string().min(1).max(100)}, {"path", zod::string().min(1).max(2000)}, {"method", zod::enumeration({"GET", "POST", "PATCH"})},
		{"body", zod::record(zod::unknown()).optional()}}).strict();
	return kSchema;
}

struct Slot {
	std::atomic<int>& running;
	const int before;
	explicit Slot(std::atomic<int>& count) : running(count), before(count.fetch_add(1)) {}
	~Slot() { running.fetch_sub(1); }
	Slot(const Slot&) = delete;
	Slot& operator=(const Slot&) = delete;
};

ServerResponse proxied(actio::ChatProxy& proxy, const ServerRequest& request) {
	const auto body = Json::parse(request.body, nullptr, false);
	const auto parsed = body.is_discarded() ? zod::Outcome{} : request_schema().parse(body);
	if (!parsed.ok()) return error_response(400, "invalid request");
	const auto& v = *parsed.value;
	const auto text = [&](const char* key) { return v.at(key).get<std::string>(); };
	const actio::ChatRequest wanted{text("teamId"), text("platform"), text("workspaceId"), text("path"), text("method"), v.contains("body") ? std::optional(v.at("body")) : std::nullopt};
	const auto answer = proxy.request(wanted);
	auto response = ServerResponse::json(answer.status, answer.body);
	response.headers.emplace_back("cache-control", "no-store");
	if (answer.retry_after) response.headers.emplace_back("retry-after", *answer.retry_after);
	return response;
}

} // namespace

bool is_actio_chat(const ServerRequest& request) { return path_below(request.path, "/v1/actio-chat").has_value(); }

std::optional<ServerResponse> handle_actio_chat(const ActioChatRouteDeps& deps, const ServerRequest& request) {
	const auto rest = path_below(request.path, "/v1/actio-chat");
	if (!rest) return std::nullopt;
	if (request.body.size() > kBodyLimit) return error_response(413, "Payload Too Large");
	if (deps.secret.empty() || !deps.proxy) return error_response(503, "Actio chat integration is not configured");
	if (!lapilli::crypto::constant_time_equal(request.header("authorization").value_or(""), "Bearer " + deps.secret)) return error_response(401, "unauthorized");
	const Slot slot(*deps.running);
	if (slot.before >= kMaxRunning) return error_response(429, "chat integration busy");
	if (request.method != "POST" || (*rest != "request" && *rest != "review")) return error_response(404, "not_found");
	if (*rest == "review") return error_response(503, "chat integration failed");
	try {
		return proxied(*deps.proxy, request);
	} catch (const std::exception&) {
		return error_response(503, "chat integration failed");
	}
}

} // namespace concordia::http
