// Domain: http-interface
#include "http/team_discord_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "org/registry.hpp"
#include "teams/surfaces.hpp"

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 512 * 1024;

//^[1-9][0-9]{16,19}$
bool is_user_id(std::string_view text) {
	return text.size() >= 17 && text.size() <= 20 && text.front() != '0' && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

const zod::Type& role_schema(bool by_tag) {
	const auto make = [](bool tag) {
		zod::ObjectType::Shape shape{{"role_name", zod::string().trim().min(1).max(100).refine(is_team_role_name, "Invalid input")},
			{"action", tag ? zod::literal("add") : zod::enumeration({"add", "remove"})}};
		if (!tag) shape.push_back({"discord_user_ids", zod::array(zod::string().regex(is_user_id), 1, 50)});
		shape.push_back({"dry_run", zod::boolean().optional()});
		shape.push_back({"reason", zod::string().trim().min(1).max(400)});
		return zod::Type(zod::object(std::move(shape)).strict());
	};
	static const zod::Type kByUser = make(false);
	static const zod::Type kByTag = make(true);
	return by_tag ? kByTag : kByUser;
}

const zod::Type& card_schema() {
	static const zod::Type kSchema = [] {
		std::vector<std::string> kinds;
		for (const auto& kind : teams::card_kinds()) kinds.emplace_back(kind.kind);
		return zod::Type(zod::object({{"kind", zod::enumeration(std::move(kinds))}, {"title", zod::string().trim().min(1).max(200)},
			{"body", zod::string().trim().min(1).max(20000)}}).strict());
	}();
	return kSchema;
}

int status_of(const Json& answer) {
	if (!answer.contains("error")) return 200;
	const auto& error = answer.at("error");
	if (error == "team_not_found") return 404;
	return error == "discord_unavailable" || error == "members_unavailable" ? 503 : 409;
}

} // namespace

bool is_team_role_name(const Json& value) {
	const auto& name = value.get_ref<const std::string&>();
	return !name.starts_with('@') && std::none_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
}

std::optional<teams::RoleRequest> parse_role_request(const Json& body) {
	const auto parsed = role_schema(false).parse(body);
	if (!parsed.ok()) return std::nullopt;
	const auto& v = *parsed.value;
	return teams::RoleRequest{v.at("role_name").get<std::string>(), v.at("action") == "add", v.at("discord_user_ids").get<std::vector<std::string>>(), v.value("dry_run", false)};
}

bool is_team_card_post(const ServerRequest& request, const std::vector<std::string>& parts) {
	return request.method == "POST" && parts.size() == 2 && parts[1] == "cards";
}

bool is_team_role_post(const ServerRequest& request, const std::vector<std::string>& parts) {
	return request.method == "POST" && parts.size() >= 2 && parts[1] == "role-assignments" && (parts.size() == 2 || (parts.size() == 3 && parts[2] == "by-tag"));
}

ServerResponse handle_team_card(org::Store& store, teams::TeamDiscord* discord, const ServerRequest& request, const std::string& id) {
	const auto team = org::find_team(store, id, true);
	if (!team) return error_response(404, "not_found");
	const auto parsed = card_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return json_response(400, Json{{"error", "invalid_card"}, {"detail", parsed.flatten()}});
	const auto& v = *parsed.value;
	const auto team_id = team->at("id").get<std::string>();
	const auto kind = v.at("kind").get<std::string>();
	const auto* target = teams::find_card_kind(kind);
	if (target->surface_required && !teams::surface_channel(store, team_id, target->surface)) {
		return json_response(409, Json{{"error", "team_surface_missing"}, {"team_id", team_id}, {"kind", kind},
			{"detail", "この種別を出す面がこのチームに用意されていません。 チームの面を再プロビジョニングしてください。"}});
	}
	if (!discord) return error_response(503, "team_discord_disabled");
	discord->post_report({team_id, kind, v.at("title").get<std::string>(), v.at("body").get<std::string>()});
	return json_response(202, Json{{"accepted", true}, {"team_id", team_id}, {"kind", kind}});
}

ServerResponse handle_team_role(org::Store& store, teams::TeamDiscord* discord, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const bool by_tag = parts.size() == 3;
	const auto body = zod::read_body(request, kBodyLimit);
	const auto parsed = role_schema(by_tag).parse(body);
	if (!parsed.ok()) {
		Json refused{{"error", "invalid_role_assignment"}};
		if (!by_tag) refused["detail"] = parsed.flatten();
		return json_response(400, refused);
	}
	if (!org::find_team(store, parts[0], false)) return error_response(404, "team_not_found");
	if (!discord) return json_response(503, by_tag ? Json{{"error", "members_unavailable"}, {"reason", "guild_unavailable"}} : Json{{"error", "discord_unavailable"}});
	const teams::RoleActor actor{"http:" + (context.web_identity ? "cernere:" + context.web_identity->user_id : std::string("local-admin")), std::nullopt, std::nullopt};
	const auto answer = by_tag
		? discord->roles().assign_by_tag(parts[0], actor, parsed.value->at("role_name").get<std::string>(), parsed.value->value("dry_run", false))
		: teams::role_outcome_json(discord->roles().assign(parts[0], actor, *parse_role_request(body)));
	return json_response(status_of(answer), answer);
}

} // namespace concordia::http
