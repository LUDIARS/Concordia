// Domain: configuration
#include "settings/bot_config.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <set>

namespace concordia::settings {

using lapilli::json::Json;

namespace {

constexpr const char* kMemberMap = "member_map_enc";
constexpr const char* kAlwaysInvite = "always_invite_enc";
constexpr std::size_t kMaxAlwaysInvite = 50;

struct Field {
	std::optional<std::string> value;
	const char* source = "none";
};

Field field(const ConfigReader& db, SettingStore store, const char* key, const config::Env& env, const char* env_name) {
	if (auto stored = db.get(store, key)) return {std::move(stored), "db"};
	if (auto from_env = env.get(env_name)) return {std::move(from_env), "env"};
	return {};
}

//有効かどうかは "1" だけ。env の側が 1 でなければ出所は none
Field enabled_field(const ConfigReader& db, SettingStore store, const char* key, const config::Env& env, const char* env_name) {
	if (auto stored = db.get(store, key)) return {std::move(stored), "db"};
	if (env.get(env_name) == std::optional<std::string>("1")) return {"1", "env"};
	return {};
}

bool env_flag(const std::optional<std::string>& raw, bool fallback) {
	const auto value = lapilli::text::ascii_lower(raw.value_or(""));
	if (value == "1" || value == "true" || value == "on" || value == "yes") return true;
	if (value == "0" || value == "false" || value == "off" || value == "no") return false;
	return fallback;
}

struct Flag {
	bool value;
	const char* source;
};

Flag flag_field(const ConfigReader& db, const char* key, const config::Env& env, const char* env_name, bool fallback) {
	if (const auto stored = db.get(SettingStore::Discord, key)) return {*stored == "1", "db"};
	const auto raw = env.get(env_name);
	return {env_flag(raw, fallback), raw ? "env" : fallback ? "default" : "none"};
}

Json text_or_null(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }
bool is_set(const Field& value) { return value.value && !value.value->empty(); }

void apply_flag(const Json& body, const char* name, SettingStore store, const char* key, ConfigOps& ops) {
	if (const auto it = body.find(name); it != body.end()) ops.set(store, key, it->get<bool>() ? "1" : "0");
}

void apply_text(const Json& body, const char* name, SettingStore store, const char* key, ConfigOps& ops) {
	const auto it = body.find(name);
	if (it == body.end()) return;
	const auto value = it->is_string() ? lapilli::text::js_trim(it->get<std::string>()) : std::string();
	if (value.empty()) ops.remove(store, key);
	else ops.set(store, key, value);
}

bool all_digits(std::string_view text) {
	return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool is_discord_id(const std::string& id) { return id.size() >= 5 && id.size() <= 32 && all_digits(id); }

bool is_slack_id(const std::string& id) {
	if (id.size() < 3 || id.size() > 32 || (id[0] != 'U' && id[0] != 'W')) return false;
	return std::all_of(id.begin() + 1, id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); });
}

//同じ Discord ID は後の値で置き換え、最初の位置を保つ
Json normalize_member_map(const Json& entries) {
	Json by_discord = Json::object();
	for (const auto& entry : entries) {
		const auto discord = lapilli::text::js_trim(entry.at("discord_user_id").get<std::string>());
		const auto slack = lapilli::text::js_trim(entry.at("slack_user_id").get<std::string>());
		if (!is_discord_id(discord)) throw InvalidMember("invalid Discord user id: " + discord);
		if (!is_slack_id(slack)) throw InvalidMember("invalid Slack user id: " + slack);
		by_discord[discord] = slack;
	}
	Json out = Json::array();
	for (const auto& [discord, slack] : by_discord.items()) out.push_back(Json{{"discord_user_id", discord}, {"slack_user_id", slack}});
	return out;
}

std::vector<std::string> normalize_always_invite(const std::vector<std::string>& user_ids) {
	std::vector<std::string> out;
	for (const auto& raw : user_ids) {
		auto id = lapilli::text::js_trim(raw);
		if (!is_slack_id(id)) throw InvalidMember("invalid Slack user id: " + id);
		if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(std::move(id));
	}
	if (out.size() > kMaxAlwaysInvite) throw InvalidMember("too many always-invite members (max " + std::to_string(kMaxAlwaysInvite) + ")");
	return out;
}

std::optional<Json> stored_array(const ConfigReader& db, const char* key) {
	const auto parsed = lapilli::json::try_parse(db.get(SettingStore::Slack, key).value_or(""));
	if (!parsed || !parsed->is_array()) return std::nullopt;
	return *parsed;
}

} // namespace

Json discord_status(const ConfigReader& db, const config::Env& env) {
	constexpr auto kStore = SettingStore::Discord;
	const auto enabled = enabled_field(db, kStore, "conn_enabled", env, "CONCORDIA_DISCORD_ENABLED");
	const auto guild = field(db, kStore, "conn_guild_id", env, "CONCORDIA_DISCORD_GUILD_ID");
	const auto application = field(db, kStore, "conn_application_id", env, "CONCORDIA_DISCORD_APPLICATION_ID");
	const auto token = field(db, kStore, "conn_token_enc", env, "CONCORDIA_DISCORD_TOKEN");
	const auto permission = flag_field(db, "conn_permission_requests_enabled", env, "CONCORDIA_DISCORD_PERMISSION_REQUESTS_ENABLED", false);
	const auto optimization = flag_field(db, "conn_message_optimization_enabled", env, "CONCORDIA_DISCORD_MESSAGE_OPTIMIZATION_ENABLED", true);
	return Json{{"enabled", enabled.value == std::optional<std::string>("1")}, {"guild_id", text_or_null(guild.value)},
		{"application_id", text_or_null(application.value)}, {"permission_requests_enabled", permission.value},
		{"message_optimization_enabled", optimization.value}, {"token_set", is_set(token)},
		{"source", Json{{"enabled", enabled.source}, {"guild_id", guild.source}, {"application_id", application.source},
					   {"permission_requests_enabled", permission.source}, {"message_optimization_enabled", optimization.source}, {"token", token.source}}}};
}

Json slack_status(const ConfigReader& db, const config::Env& env) {
	constexpr auto kStore = SettingStore::Slack;
	const auto enabled = enabled_field(db, kStore, "enabled", env, "CONCORDIA_SLACK_ENABLED");
	const auto channel = field(db, kStore, "channel_id", env, "CONCORDIA_SLACK_CHANNEL_ID");
	const auto bot = field(db, kStore, "bot_token_enc", env, "CONCORDIA_SLACK_BOT_TOKEN");
	const auto app = field(db, kStore, "app_token_enc", env, "CONCORDIA_SLACK_APP_TOKEN");
	return Json{{"enabled", enabled.value == std::optional<std::string>("1")}, {"channel_id", text_or_null(channel.value)}, {"bot_token_set", is_set(bot)},
		{"app_token_set", is_set(app)},
		{"source", Json{{"enabled", enabled.source}, {"channel_id", channel.source}, {"bot_token", bot.source}, {"app_token", app.source}}}};
}

void apply_discord_patch(const Json& body, ConfigOps& ops) {
	constexpr auto kStore = SettingStore::Discord;
	apply_flag(body, "enabled", kStore, "conn_enabled", ops);
	apply_flag(body, "permission_requests_enabled", kStore, "conn_permission_requests_enabled", ops);
	apply_flag(body, "message_optimization_enabled", kStore, "conn_message_optimization_enabled", ops);
	apply_text(body, "guild_id", kStore, "conn_guild_id", ops);
	apply_text(body, "application_id", kStore, "conn_application_id", ops);
	apply_text(body, "token", kStore, "conn_token_enc", ops);
}

void apply_slack_patch(const Json& body, ConfigOps& ops) {
	constexpr auto kStore = SettingStore::Slack;
	apply_flag(body, "enabled", kStore, "enabled", ops);
	apply_text(body, "channel_id", kStore, "channel_id", ops);
	apply_text(body, "bot_token", kStore, "bot_token_enc", ops);
	apply_text(body, "app_token", kStore, "app_token_enc", ops);
}

Json slack_member_map(const ConfigReader& db) {
	const auto stored = stored_array(db, kMemberMap);
	Json entries = Json::array();
	if (!stored) return entries;
	for (const auto& entry : *stored) {
		const auto text = [&entry](const char* name) { return entry.is_object() && entry.contains(name) && entry.at(name).is_string(); };
		if (text("discord_user_id") && text("slack_user_id")) entries.push_back(entry);
	}
	try {
		return normalize_member_map(entries);
	} catch (const InvalidMember&) {
		return Json::array();
	}
}

void set_slack_member_map(const Json& entries, ConfigOps& ops) {
	const auto normalized = normalize_member_map(entries);
	if (normalized.empty()) ops.remove(SettingStore::Slack, kMemberMap);
	else ops.set(SettingStore::Slack, kMemberMap, lapilli::json::stringify(normalized));
}

std::vector<std::string> slack_always_invite(const ConfigReader& db) {
	const auto stored = stored_array(db, kAlwaysInvite);
	std::vector<std::string> ids;
	if (!stored) return ids;
	for (const auto& item : *stored) {
		if (item.is_string()) ids.push_back(item.get<std::string>());
	}
	try {
		return normalize_always_invite(ids);
	} catch (const InvalidMember&) {
		return {};
	}
}

void set_slack_always_invite(const std::vector<std::string>& user_ids, ConfigOps& ops) {
	const auto normalized = normalize_always_invite(user_ids);
	if (normalized.empty()) ops.remove(SettingStore::Slack, kAlwaysInvite);
	else ops.set(SettingStore::Slack, kAlwaysInvite, lapilli::json::stringify(Json(normalized)));
}

std::optional<std::string> discord_env_with_db(const ConfigReader& db, const config::Env& env, std::string_view name) {
	const auto stored = [&db](const char* key) -> std::optional<std::string> {
		auto value = lapilli::text::js_trim(db.get(SettingStore::Discord, key).value_or(""));
		if (value.empty()) return std::nullopt;
		return value;
	};
	if (name == "CONCORDIA_DISCORD_TOKEN") {
		if (auto token = stored("conn_token_enc")) return token;
	} else if (name == "CONCORDIA_DISCORD_GUILD_ID") {
		if (auto guild = stored("conn_guild_id")) return guild;
	} else if (name == "CONCORDIA_DISCORD_ENABLED") {
		if (const auto enabled = stored("conn_enabled"); enabled && *enabled != "1") return std::nullopt;
	}
	return env.get(name);
}

} // namespace concordia::settings
