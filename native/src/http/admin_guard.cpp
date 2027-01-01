// Domain: http-interface
#include "http/admin_guard.hpp"

#include <lapilli/text.hpp>

#include "federation/protocol.hpp"
#include "federation/transport_policy.hpp"
#include "http/staff_routes.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <array>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

std::optional<ServerResponse> admin_rejection(const ServerRequest& request, const RequestContext& context) {
	return is_read(request) ? viewer_rejection(request, context) : admin_actor_rejection(context.admin_actor);
}

std::optional<ServerResponse> viewer_rejection(const ServerRequest& request, const RequestContext& context) {
	const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
	if (context.viewer.is_admin || context.client || local) return std::nullopt;
	if (context.assistant && context.assistant->reads_pages && is_read(request)) return std::nullopt;
	return error_response(403, "loopback_only");
}

HumanProof human_proof(const RequestContext& context) {
	//鍵を持つ道具と画面の会話の AI は、トークンが一緒に付いていても人として扱わない
	if (context.client || context.assistant) return {error_response(403, "human_only"), {}};
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return {std::move(rejected), {}};
	return {std::nullopt, context.viewer.user_id.value_or(federation::kAdminTokenActor)};
}

std::expected<std::string, ServerResponse> person_on_screen(const ServerRequest& request, const RequestContext& context) {
	if (context.client || context.assistant) return std::unexpected(error_response(403, "human_only"));
	if (!context.public_side || !context.web_identity) return std::unexpected(error_response(403, "cernere_login_required"));
	const auto host = request.header("host").value_or("");
	if (request.header("sec-fetch-site") != std::optional<std::string>("same-origin") || request.header("origin") != std::optional("https://" + host)) return std::unexpected(error_response(403, "same_origin_only"));
	return context.web_identity->user_id;
}

bool is_local_service(const ServerRequest& request) {
	if (!federation::is_loopback_address(request.remote_address)) return false;
	static constexpr std::array<std::string_view, 5> kForwarded = {"origin", "sec-fetch-site", "forwarded", "x-forwarded-for", "cf-connecting-ip"};
	return std::none_of(kForwarded.begin(), kForwarded.end(), [&](std::string_view name) { return request.header(name).value_or("") != ""; });
}

ServerResponse json_response(int status, const Json& body) { return ServerResponse::json(status, lapilli::json::stringify(body)); }

lapilli::http::ServerResponse workflow_disabled_response(const std::string& key, const std::string& label) {
	const auto setting = "admin.workflow." + key + ".enabled";
	const auto env = "CONCORDIA_WORKFLOW_" + lapilli::text::ascii_upper(key) + "_ENABLED";
	return json_response(409, lapilli::Json{{"error", "workflow_disabled"}, {"workflow", key},
		{"reason", "ワークフロー \"" + label + "\" は設定で無効です。 有効化するには " + setting + " (または env " + env + ") を有効にしてください。"},
		{"setting_key", setting}, {"env_name", env}});
}

ServerResponse error_response(int status, std::string_view message) { return json_response(status, Json{{"error", std::string(message)}}); }

std::optional<std::string> path_below(std::string_view path, std::string_view prefix) {
	if (!path.starts_with(prefix)) return std::nullopt;
	auto rest = path.substr(prefix.size());
	if (rest.empty()) return std::string();
	if (rest.front() != '/') return std::nullopt;
	return std::string(rest.substr(1));
}

std::vector<std::string> path_segments(std::string_view rest) {
	std::vector<std::string> out;
	if (rest.empty()) return out;
	std::size_t start = 0;
	while (start <= rest.size()) {
		const auto end = std::min(rest.find('/', start), rest.size());
		const auto piece = rest.substr(start, end - start);
		const auto decoded = lapilli::url::decode_uri_component(piece);
		out.push_back(decoded ? *decoded : std::string(piece));
		start = end + 1;
	}
	return out;
}

} // namespace concordia::http
