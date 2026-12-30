// Domain: http-interface
#include "http/bot_admin_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "settings/bot_config.hpp"

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 256 * 1024;

const zod::Type& discord_schema() {
	static const zod::Type kSchema = zod::object({{"enabled", zod::boolean().optional()}, {"guild_id", zod::string().max(64).nullable().optional()},
		{"application_id", zod::string().max(64).nullable().optional()}, {"token", zod::string().max(256).nullable().optional()},
		{"permission_requests_enabled", zod::boolean().optional()}, {"message_optimization_enabled", zod::boolean().optional()}});
	return kSchema;
}

const zod::Type& slack_schema() {
	static const zod::Type kSchema = zod::object({{"enabled", zod::boolean().optional()}, {"channel_id", zod::string().max(64).nullable().optional()},
		{"bot_token", zod::string().max(256).nullable().optional()}, {"app_token", zod::string().max(256).nullable().optional()}});
	return kSchema;
}

const zod::Type& member_map_schema() {
	static const zod::Type kSchema = zod::object({{"entries",
		zod::array(zod::object({{"discord_user_id", zod::string().max(64)}, {"slack_user_id", zod::string().max(64)}}).strict(), std::nullopt, 500)}}).strict();
	return kSchema;
}

const zod::Type& always_invite_schema() {
	static const zod::Type kSchema = zod::object({{"user_ids", zod::array(zod::string().max(64), std::nullopt, 50)}}).strict();
	return kSchema;
}

struct Platform {
	const zod::Type& schema;
	Json (*status)(const settings::ConfigReader&, const config::Env&);
	void (*apply)(const Json&, settings::ConfigOps&);
	app::BotSwitch* bot;
};

Json status_payload(const BotAdminDeps& deps, const Platform& platform) {
	const auto snapshot = deps.tables->snapshot();
	auto out = platform.status(snapshot, *deps.env);
	out["runtime"] = platform.bot->status();
	return out;
}

ServerResponse config_route(const BotAdminDeps& deps, const Platform& platform, const ServerRequest& request) {
	if (is_read(request)) return json_response(200, status_payload(deps, platform));
	const auto parsed = platform.schema.parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	deps.tables->transaction([&](settings::ConfigOps& ops) { platform.apply(*parsed.value, ops); });
	return json_response(200, Json{{"ok", true}, {"status", status_payload(deps, platform)}, {"restart", Json{{"ok", true}, {"status", "process_restart_required"}}}});
}

ServerResponse action_route(app::BotSwitch& bot, const std::string& action) {
	const auto result = action == "start" ? bot.start() : action == "stop" ? bot.stop() : bot.restart();
	return json_response(result.ok ? 200 : 500, result.json());
}

ServerResponse member_map_route(const BotAdminDeps& deps, const ServerRequest& request) {
	if (!is_read(request)) {
		const auto parsed = member_map_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return parsed.message_response();
		deps.tables->transaction([&](settings::ConfigOps& ops) { settings::set_slack_member_map(parsed.value->at("entries"), ops); });
	}
	return json_response(200, Json{{"entries", settings::slack_member_map(deps.tables->snapshot())}});
}

ServerResponse always_invite_route(const BotAdminDeps& deps, const ServerRequest& request) {
	if (!is_read(request)) {
		const auto parsed = always_invite_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return parsed.message_response();
		const auto ids = parsed.value->at("user_ids").get<std::vector<std::string>>();
		deps.tables->transaction([&](settings::ConfigOps& ops) { settings::set_slack_always_invite(ids, ops); });
	}
	return json_response(200, Json{{"user_ids", settings::slack_always_invite(deps.tables->snapshot())}});
}

bool is_action(const std::string& name) { return name == "start" || name == "stop" || name == "restart"; }

} // namespace

bool bot_admin_needs_lane(const ServerRequest& request) {
	return request.method == "POST" && (request.path.starts_with("/v1/admin/discord/") || request.path.starts_with("/v1/admin/slack/"));
}

std::optional<ServerResponse> handle_bot_admin(const BotAdminDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/admin");
	if (!rest) return std::nullopt;
	const auto parts = path_segments(*rest);
	if (parts.empty() || (parts[0] != "discord" && parts[0] != "slack")) return std::nullopt;
	if (parts.size() != 2) return error_response(404, "not_found");
	const bool slack = parts[0] == "slack";
	const auto& name = parts[1];
	const bool config_like = name == "config" || (slack && (name == "member-map" || name == "always-invite"));
	const bool action = is_action(name) && request.method == "POST";
	if (!action && !(config_like && (is_read(request) || request.method == "PUT"))) return error_response(404, "not_found");
	if (auto rejected = admin_rejection(request, context)) return rejected;
	const Platform platform = slack ? Platform{slack_schema(), settings::slack_status, settings::apply_slack_patch, deps.slack}
									: Platform{discord_schema(), settings::discord_status, settings::apply_discord_patch, deps.discord};
	if (!platform.bot) return json_response(503, Json{{"ok", false}, {"error", std::string(parts[0]) + "_admin_not_ready"}});
	if (action) return action_route(*platform.bot, name);
	if (!deps.tables || !deps.env) return error_response(503, "admin_settings_unavailable");
	if (!is_read(request) && !deps.writable) return error_response(503, "admin_settings_disabled");
	try {
		if (name == "member-map") return member_map_route(deps, request);
		if (name == "always-invite") return always_invite_route(deps, request);
		return config_route(deps, platform, request);
	} catch (const settings::InvalidMember& error) {
		return error_response(400, error.what());
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("bot settings failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
