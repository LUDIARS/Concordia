// Domain: chat-platforms
#include "teams/goal.hpp"

#include "org/registry.hpp"
#include "teams/roles.hpp"
#include "teams/surfaces.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::teams {

namespace {

constexpr std::size_t kMaxBody = 1900;
constexpr std::size_t kNonceLength = 25;

std::string hash_of(const Json& parts) { return lapilli::crypto::sha256_hex(lapilli::json::stringify(parts)); }

struct Target {
	std::string error;	//空でなければ断る文
	std::string bot_id;
};

bool can(std::uint64_t held, std::uint64_t wanted) { return (held & wanted) == wanted; }

Target check_target(org::Store& store, const Guild& guild, const GoalRequest& request) {
	using namespace permission;
	const auto initial = org::find_team(store, request.team_id, false);
	if (!initial || org::text_of(*initial, "subsidiary_id") != request.subsidiary_id || surface_channel(store, request.team_id, kGoalSurface) != request.channel_id) {
		return {"指定チームの「目標」チャンネルで実行してください。", {}};
	}
	const auto channel = guild.channel(request.channel_id);
	const auto info = guild.info();
	const auto actor = guild.member(request.actor_id);
	const auto bot = guild.member(guild.bot_user_id());
	if (!channel || !channel->is(ChannelType::text)) return {"登録された目標チャンネルを確認できませんでした。", {}};
	if (!can(info.permissions_of(actor.user_id, actor.roles), manage_roles) || !can(channel->permissions_of(info, actor.user_id, actor.roles), view_channel | send_messages)) {
		return {"ロール管理権限と目標チャンネルへの投稿権限が必要です。", {}};
	}
	//Discord を読んでいる間に登録が変わりうるので、もう一度読む
	const auto team = org::find_team(store, request.team_id, false);
	if (!team || org::text_of(*team, "subsidiary_id") != request.subsidiary_id) return {"チームの所属を確認できませんでした。", {}};
	GoalTeam registered{request.subsidiary_id, org::text_of(*team, "discord_category_id"), surface_channel(store, request.team_id, kGoalSurface),
		is_exclusive_surface(store, request.team_id, kGoalSurface, request.channel_id), role_settings(*team).role_names, {}};
	for (const auto& other : org::list_teams(store, request.subsidiary_id)) {
		if (other.at("id") == request.team_id) continue;
		const auto names = role_settings(other).role_names;
		registered.other_role_names.insert(registered.other_role_names.end(), names.begin(), names.end());
	}
	if (!goal_target_matches(registered, request, *channel, guild.id(), info.roles)) return {"目標チャンネルとチームロールの登録を照合できませんでした。", {}};
	const auto* top = info.highest(actor.roles);
	if (actor.user_id != info.owner_id && !(top && is_above(*top, *info.role(request.role_id)))) return {"指定ロールを管理できる運用担当者が実行してください。", {}};
	//登録の役職はメンションを許していないので、Bot がすべての役職へ知らせられるときだけ送る
	if (!can(channel->permissions_of(info, bot.user_id, bot.roles), view_channel | send_messages | mention_everyone)) {
		return {"現在のBot権限では指定ロールに通知できません。", {}};
	}
	return {{}, bot.user_id};
}

struct Receipt {
	std::string fingerprint;
	std::optional<std::string> message_id;
};

//新しいキーなら予約して nullopt、前の予約があればそれを返す
std::optional<Receipt> reserve(org::Store& store, const std::string& guild_id, const GoalRequest& request, const std::string& fingerprint) {
	return store.write([&](org::Tx& tx) -> std::optional<Receipt> {
		const std::vector<Json> key{guild_id, request.team_id, request.request_key};
		auto values = key;
		values.emplace_back(fingerprint);
		if (tx.exec("INSERT INTO team_goal_announcements(guild_id, team_id, request_key, fingerprint) VALUES (?, ?, ?, ?) ON CONFLICT DO NOTHING", values) == 1) return std::nullopt;
		const auto row = tx.first("SELECT fingerprint, message_id FROM team_goal_announcements WHERE guild_id = ? AND team_id = ? AND request_key = ?", key);
		if (!row) throw std::runtime_error("team goal reservation missing");
		return Receipt{row->at("fingerprint").get<std::string>(), org::text_of(*row, "message_id")};
	});
}

void confirm(org::Store& store, const std::string& guild_id, const GoalRequest& request, const std::string& message_id) {
	const auto changed = store.write([&](org::Tx& tx) {
		return tx.exec("UPDATE team_goal_announcements SET message_id = ? WHERE guild_id = ? AND team_id = ? AND request_key = ? AND message_id IS NULL",
			{message_id, guild_id, request.team_id, request.request_key});
	});
	if (changed != 1) throw std::runtime_error("team goal receipt could not be saved");
}

//投稿が頼んだとおりか (Bot が、そのチャンネルに、その役職 1 つだけへ)
bool is_expected_post(const Json& posted, const Json& message, const GoalRequest& request, const std::string& bot_id) {
	return posted.is_object() && org::text_of(posted.value("author", Json::object()), "id") == bot_id && org::text_of(posted, "channel_id") == request.channel_id &&
		posted.value("content", Json(nullptr)) == message.at("content") && posted.value("mention_everyone", Json(false)) == false &&
		posted.value("mentions", Json::array()).empty() && posted.value("mention_roles", Json::array()) == Json::array({request.role_id});
}

std::string announce(org::Store& store, const Guild& guild, const GoalRequest& request, const std::function<void(const std::string&)>& warn) {
	const auto target = check_target(store, guild, request);
	if (!target.error.empty()) return target.error;
	const auto nonce = hash_of(Json::array({"team-goal", guild.id(), request.team_id, request.request_key})).substr(0, kNonceLength);
	const auto message = goal_message(request.role_id, request.body, nonce);
	if (!message) return "空欄やメンションを含む本文は投稿できません。本文を確認してください。";
	const auto fingerprint = hash_of(Json::array({request.channel_id, message->at("content")}));
	const auto link = [&](const std::string& id) { return "\nhttps://discord.com/channels/" + guild.id() + "/" + request.channel_id + "/" + id; };
	const auto unknown = [&] {
		warn("team-goal receipt unknown team=" + request.team_id + " key=" + request.request_key);
		return std::string("投稿結果を確定できません。同じ告知を別キーで実行する前に、目標チャンネルのBot投稿を確認してください。");
	};
	if (const auto receipt = reserve(store, guild.id(), request, fingerprint)) {
		if (receipt->fingerprint != fingerprint) return "この依頼キーは異なる内容または宛先で使われています。";
		return receipt->message_id ? "この依頼は投稿済みです。" + link(*receipt->message_id) : unknown();
	}
	try {
		const auto posted = guild.send(request.channel_id, *message);
		if (!is_expected_post(posted, *message, request, target.bot_id)) return unknown();
		const auto id = posted.at("id").get<std::string>();
		confirm(store, guild.id(), request, id);
		return "目標を投稿しました。" + link(id);
	} catch (const std::exception&) {
		//応答や受領の記録を失っただけで、Discord は受け取っているかもしれない
		return unknown();
	}
}

} // namespace

std::optional<Json> goal_message(const std::string& role_id, const std::string& body, const std::string& nonce) {
	const auto content = lapilli::text::js_trim(body);
	const auto lowered = lapilli::text::ascii_lower(content);
	if (content.empty() || lapilli::text::js_length(content) > kMaxBody) return std::nullopt;
	for (const char* mention : {"<@", "@everyone", "@here"}) {
		if (lowered.find(mention) != std::string::npos) return std::nullopt;
	}
	return Json{{"content", "<@&" + role_id + ">\n" + content}, {"allowed_mentions", Json{{"parse", Json::array()}, {"roles", Json::array({role_id})}, {"users", Json::array()}, {"replied_user", false}}},
		{"nonce", nonce}, {"enforce_nonce", true}};
}

bool goal_target_matches(const GoalTeam& team, const GoalRequest& request, const Channel& channel, const std::string& guild_id, const std::vector<Role>& roles) {
	if (team.subsidiary_id != request.subsidiary_id || !team.category_id || !team.exclusive || team.goal_channel_id != request.channel_id || channel.id != request.channel_id ||
		channel.guild_id != guild_id || channel.parent_id != team.category_id) {
		return false;
	}
	const auto role = std::find_if(roles.begin(), roles.end(), [&](const Role& r) { return r.id == request.role_id; });
	if (role == roles.end() || role->id == guild_id) return false;
	if (std::find(team.other_role_names.begin(), team.other_role_names.end(), role->name) != team.other_role_names.end()) return false;
	return choose_role(role->name, team.role_names, roles).error.empty();
}

std::string announce_goal(org::Store& store, const Guild& guild, const GoalRequest& request, const std::function<void(const std::string&)>& warn) {
	try {
		return announce(store, guild, request, warn);
	} catch (const std::exception&) {
		warn("team-goal lookup or reservation failed team=" + request.team_id + " key=" + request.request_key);
		return "目標アナウンスの設定・権限または配信台帳を確認できませんでした。";
	}
}

} // namespace concordia::teams
