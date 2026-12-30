// Domain: http-interface
#include "http/discord_chat_relay_routes.hpp"

#include "chat_relay/secrets.hpp"
#include "federation/transport_policy.hpp"
#include "http/staff_routes.hpp"
#include "http/zod_check.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace cr = concordia::chat_relay;

namespace {

constexpr std::string_view kRoot = "/v1/admin/discord-chat-relay";
//これを超える値は貼り間違いとして弾く (LINE と同じ上限)
constexpr std::size_t kMaxSecretLength = 4096;
constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

//path を "/" で分けて、各部分の percent を戻す (Hono の c.req.param と同じ。戻せなければそのまま)
std::vector<std::string> segments(std::string_view rest) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (start <= rest.size()) {
		const auto slash = rest.find('/', start);
		const auto piece = rest.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
		const auto decoded = lapilli::url::decode_uri_component(piece);
		out.push_back(decoded ? *decoded : std::string(piece));
		if (slash == std::string_view::npos) break;
		start = slash + 1;
	}
	return out;
}

//{ "value": "..." } の value (前後の空白を落とす)。空・長すぎ・形違いは nullopt
std::optional<std::string> read_secret_value(const ServerRequest& request) {
	const Json body = zod::read_body(request, kBodyLimit);
	if (!body.is_object()) return std::nullopt;
	const auto it = body.find("value");
	if (it == body.end() || !it->is_string()) return std::nullopt;
	auto value = lapilli::text::js_trim(it->get<std::string>());
	if (value.empty() || lapilli::text::js_length(value) > kMaxSecretLength) return std::nullopt;
	return value;
}

Json status_with_ok(line_webhook::SettingsStore& store, const std::string& target) {
	Json out = Json::object();
	out["ok"] = true;
	out["relay_token_set"] = cr::relay_token_set(store, target);
	return out;
}

ServerResponse targets_route(const DiscordChatRelayAdminDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto targets = deps.targets();
	//GET /targets
	if (parts.size() == 1) {
		if (request.method != "GET" && request.method != "HEAD") return error(404, "not_found");
		Json list = Json::array();
		for (const auto& target : targets) {
			Json item = Json::object();
			item["name"] = target.name;
			item["enabled"] = target.enabled;
			item["channel_ids"] = target.channel_ids;
			item["relay_token_set"] = cr::relay_token_set(*deps.settings, target.name);
			list.push_back(std::move(item));
		}
		Json body = Json::object();
		body["targets"] = std::move(list);
		return json(200, body);
	}
	//PUT|DELETE /targets/:target/secrets/:field
	if (parts.size() != 4 || parts[2] != "secrets" || (request.method != "PUT" && request.method != "DELETE")) {
		return error(404, "not_found");
	}
	const auto& name = parts[1];
	const auto& field = parts[3];
	//登録済みの target (enabled は問わない) と既知の項目だけを受け付ける
	const bool known = std::any_of(targets.begin(), targets.end(), [&name](const cr::Target& target) { return target.name == name; });
	if (!known) return error(404, "unknown_target");
	if (!cr::is_secret_field(field)) return error(404, "unknown_field");
	const auto key = cr::secret_key(name, field);
	if (request.method == "PUT") {
		const auto value = read_secret_value(request);
		if (!value) {
			Json body = Json::object();
			body["error"] = "invalid_value";
			body["detail"] = "1〜" + std::to_string(kMaxSecretLength) + " 文字で入力します";
			return json(400, body);
		}
		deps.settings->set(key, *value);
	} else {
		deps.settings->remove(key);
	}
	return json(200, status_with_ok(*deps.settings, name));
}

} // namespace

std::optional<ServerResponse> handle_discord_chat_relay_admin(const DiscordChatRelayAdminDeps& deps, const ServerRequest& request,
	const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (read) {
		const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
		if (!context.viewer.is_admin && !local) return error(403, "loopback_only");
	} else if (auto rejected = admin_actor_rejection(context.admin_actor)) {
		return std::move(*rejected);
	}
	if (!deps.settings || !deps.targets) return error(503, "discord_chat_relay_unavailable");
	if (path.size() <= kRoot.size() + 1) return error(404, "not_found");
	const auto parts = segments(path.substr(kRoot.size() + 1));
	if (parts.empty()) return error(404, "not_found");
	try {
		if (parts[0] == "targets") return targets_route(deps, request, parts);
	} catch (const std::exception&) {
		//DB の文言などは返さない
		return error(500, "internal_error");
	}
	return error(404, "not_found");
}

} // namespace concordia::http
