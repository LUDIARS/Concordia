// Domain: chat-platforms
#include "teams/commands.hpp"

#include "http/team_discord_routes.hpp"
#include "org/registry.hpp"
#include "teams/goal.hpp"
#include "teams/panel.hpp"

#include <algorithm>

namespace concordia::teams {

namespace {

using notify::InteractionContext;
using notify::InteractionReply;

constexpr int kString = 3;
constexpr int kBoolean = 5;
constexpr int kUser = 6;
constexpr int kRole = 8;

constexpr const char* kNeedsManageRoles = "このサーバーの「ロールの管理」権限が必要です。";
constexpr const char* kNoTeam = "このサーバーのチームが見つかりません。";

Json option(int type, const char* name, const char* description, bool required, std::optional<int> max_length = std::nullopt) {
	Json out{{"type", type}, {"name", name}, {"description", description}, {"required", required}};
	if (max_length) out["max_length"] = *max_length;
	return out;
}

std::string text_option(const InteractionContext& context, const char* name) {
	for (const auto& item : context.options) {
		if (org::text_of(item, "name") == name) return org::text_of(item, "value").value_or("");
	}
	return {};
}

bool bool_option(const InteractionContext& context, const char* name) {
	return std::any_of(context.options.begin(), context.options.end(),
		[&](const Json& item) { return org::text_of(item, "name") == name && item.value("value", Json(false)) == true; });
}

bool is_request_key(const std::string& key) {
	return !key.empty() && key.size() <= 64 && std::all_of(key.begin(), key.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
	});
}

std::optional<InteractionReply> refuse(const char* text) { return InteractionReply{text, true, Json::array()}; }

//本社のチームだけ
std::optional<std::string> team_id_of(TeamDiscord& teams, const InteractionContext& context) {
	const auto team = org::find_team(teams.store(), text_option(context, "team"), true);
	if (!team || !team->at("subsidiary_id").is_null()) return std::nullopt;
	return team->at("id").get<std::string>();
}

bool may_manage_roles(TeamDiscord& teams, const InteractionContext& context) {
	const auto guild = teams.guild(std::nullopt);
	return guild && context.guild_id == guild->id() && (context.member_permissions & (permission::manage_roles | permission::administrator)) != 0;
}

std::optional<RoleRequest> role_request(const InteractionContext& context) {
	return http::parse_role_request(Json{{"role_name", text_option(context, "role")}, {"action", text_option(context, "action")},
		{"discord_user_ids", Json::array({text_option(context, "member")})}, {"reason", text_option(context, "reason")}, {"dry_run", bool_option(context, "dry_run")}});
}

std::string role_answer(const RoleOutcome& outcome) {
	if (!outcome.error.empty()) return "ロールを変更できませんでした。理由 " + outcome.error;
	std::string out = outcome.dry_run ? "変更予定" : "処理結果";
	for (const auto& result : outcome.results) out += "\n" + result.user_id + " " + result.status + (result.reason ? " (" + *result.reason + ")" : "");
	return out;
}

notify::SlashCommand command(std::string name, std::string description, Json options, Post post) {
	notify::SlashCommand out;
	out.name = std::move(name);
	out.description = std::move(description);
	out.options = std::move(options);
	out.default_member_permissions = std::to_string(permission::manage_roles);
	out.guild_only = true;
	out.defer = true;
	out.post = [post = std::move(post)](const InteractionContext&, std::function<void()> job) { return post(std::move(job)); };
	return out;
}

} // namespace

notify::SlashCommand team_role_command(TeamDiscord& teams, Post post) {
	auto action = option(kString, "action", "付与または解除", true);
	action["choices"] = Json::array({Json{{"name", "付与"}, {"value", "add"}}, Json{{"name", "解除"}, {"value", "remove"}}});
	auto out = command("team-role", "チームの登録ロールをメンバーに付け外しする",
		Json::array({option(kString, "team", "チームの slug または ID", true, 120), option(kString, "role", "チームに登録したロール名", true, 100), std::move(action),
			option(kUser, "member", "メンションから対象メンバーを選択", true), option(kString, "reason", "操作の理由", true, 400),
			option(kBoolean, "dry_run", "変更せず結果を確認する", false)}), std::move(post));
	out.guard = [&teams](const InteractionContext& context) -> std::optional<InteractionReply> {
		if (!may_manage_roles(teams, context)) return refuse(kNeedsManageRoles);
		if (!team_id_of(teams, context)) return refuse(kNoTeam);
		if (!role_request(context)) return refuse("ロール名と理由を確認してください。");
		return std::nullopt;
	};
	out.run = [&teams](const InteractionContext& context) -> InteractionReply {
		const auto team_id = team_id_of(teams, context);
		const auto request = role_request(context);
		if (!team_id || !request) return *refuse(kNoTeam);
		return {role_answer(teams.roles().assign(*team_id, {"discord:" + context.user_id, context.user_id, context.guild_id}, *request)), true, Json::array()};
	};
	return out;
}

notify::SlashCommand team_goal_command(TeamDiscord& teams, Post post) {
	auto key = option(kString, "key", "再確認にも使う依頼キー（半角英数・_・-）", true, 64);
	key["min_length"] = 1;
	auto out = command("team-goal", "登録したチームロール宛てに目標を告知する",
		Json::array({option(kString, "team", "チームの slug または ID", true, 120), option(kRole, "role", "チームに登録したロール", true), std::move(key),
			option(kString, "body", "目標の本文", true, 1900)}), std::move(post));
	out.guard = [&teams](const InteractionContext& context) -> std::optional<InteractionReply> {
		if (!may_manage_roles(teams, context)) return refuse(kNeedsManageRoles);
		if (!is_request_key(text_option(context, "key"))) return refuse("依頼キーには半角英数・_・- を使ってください。");
		if (!team_id_of(teams, context)) return refuse(kNoTeam);
		return std::nullopt;
	};
	out.run = [&teams](const InteractionContext& context) -> InteractionReply {
		const auto team_id = team_id_of(teams, context);
		const auto guild = teams.guild(std::nullopt);
		if (!team_id || !guild) return *refuse(kNoTeam);
		const GoalRequest request{std::nullopt, *team_id, context.channel_id, text_option(context, "role"), context.user_id, text_option(context, "key"), text_option(context, "body")};
		return {announce_goal(teams.store(), *guild, request, [&teams](const std::string& message) { teams.log(message); }), true, Json::array()};
	};
	return out;
}

bool handle_panel_component(const notify::ComponentInteraction& interaction, const PanelButtonDeps& deps) {
	const auto control = parse_panel_control(interaction.custom_id);
	if (!control) return false;
	const auto reply = [&](const std::string& content) {
		deps.responder.callback(interaction,
			Json{{"type", 4}, {"data", Json{{"content", content}, {"flags", 64}, {"allowed_mentions", Json{{"parse", Json::array()}}}}}});
		return true;
	};
	if (interaction.guild_id != deps.guild_id) return reply(std::string(notify::kInteractionOutsideGuild));
	if (!deps.allowed(interaction.user_id)) {
		return reply("チームの一時停止 / 再開には社員名簿の session_end 権限 (管理職以上) が必要です。");
	}
	auto& store = deps.teams->store();
	const auto before = org::find_team(store, control->team_id, false);
	//操作面に出るのは本社のチームだけ
	const auto after = before && before->at("subsidiary_id").is_null() ? org::set_team_suspended(store, deps.teams->clock(), control->team_id, control->suspend) : std::nullopt;
	if (!after) return reply("このチームは既に存在しません。");
	if (before->at("suspended_at").is_null() == control->suspend) deps.teams->team_changed(control->team_id, {"suspended_at"});
	const auto name = "**" + after->at("name").get<std::string>() + "** ";
	return reply(control->suspend ? "⏸ " + name + "を一時停止しました。定時ジョブ (朝礼・定例・issue scout・タスク整理) の対象から外れます。"
								  : "▶ " + name + "を再開しました。定時ジョブの対象に戻ります。");
}

} // namespace concordia::teams
