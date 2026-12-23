#include "unity_hub/discord.hpp"

#include "org/store.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::unity_hub {

namespace {

using lapilli::text::js_slice;
using org::text_of;
using teams::ChannelType;
using teams::DiscordError;
namespace permission = teams::permission;

constexpr std::int64_t kCacheMs = 60 * 1000;
constexpr std::int64_t kNamesMs = 10 * 60 * 1000;
constexpr const char* kWebhookName = "GLab Unity Hub";
constexpr std::string_view kCdn = "https://cdn.discordapp.com/";
constexpr std::int64_t kDiscordEpochMs = 1420070400000;
//Discord の JSON エラーの code
constexpr std::int64_t kUnknownUser = 10013;
constexpr std::int64_t kUnknownEmoji = 10014;
constexpr std::int64_t kMissingAccess = 50001;

//REST の失敗を契約の誤りにする
template <class Work>
auto guarded(Work&& work) {
	try {
		return work();
	} catch (const HubError&) {
		throw;
	} catch (const std::exception&) {
		throw HubError(ErrorCode::upstream_unavailable, "Discord is unavailable");
	}
}

std::uint64_t number_of(const std::string& id) {
	std::uint64_t value = 0;
	std::from_chars(id.data(), id.data() + id.size(), value);
	return value;
}

std::string avatar_url(const teams::Member& member, const std::string& guild_id) {
	const auto image = [](const std::string& path, const std::string& hash) { return std::string(kCdn) + path + hash + (hash.starts_with("a_") ? ".gif" : ".webp"); };
	if (member.guild_avatar) return image("guilds/" + guild_id + "/users/" + member.user_id + "/avatars/", *member.guild_avatar);
	if (member.avatar) return image("avatars/" + member.user_id + "/", *member.avatar);
	return std::string(kCdn) + "embed/avatars/" + std::to_string((number_of(member.user_id) >> 22) % 6) + ".png";
}

Json no_mentions() { return Json{{"parse", Json::array()}}; }

std::string unity_prefixed(const std::string& name, const std::string& content) {
	return js_slice(name + " (Unity): " + content, 0, static_cast<long long>(notify::kDiscordContentMaxChars));
}

//names は表示名の表。Gateway の知らせには member が付くので要らない
Json message_summary(const Json& row, const std::map<std::string, std::string>& names) {
	const Json author = row.value("author", Json::object());
	const auto author_id = text_of(author, "id").value_or("");
	auto name = text_of(author, "global_name").value_or(text_of(author, "username").value_or(""));
	if (const auto known = names.find(author_id); known != names.end()) name = known->second;
	if (const auto member = row.find("member"); member != row.end() && member->is_object()) name = text_of(*member, "nick").value_or(name);
	const auto id = text_of(row, "id").value_or("");
	Json attachments = Json::array();
	if (const auto files = row.find("attachments"); files != row.end() && files->is_array()) {
		for (const auto& file : *files) attachments.push_back(Json{{"name", text_of(file, "filename").value_or("")}, {"url", text_of(file, "url").value_or("")}});
	}
	Json out{{"id", id}, {"authorName", name}, {"content", text_of(row, "content").value_or("")},
		{"createdAt", shared::format_iso_ms(static_cast<std::int64_t>(number_of(id) >> 22) + kDiscordEpochMs)}, {"attachments", std::move(attachments)}};
	if (const auto reference = row.find("message_reference"); reference != row.end() && reference->is_object()) {
		if (const auto reply = text_of(*reference, "message_id")) out["replyTo"] = *reply;
	}
	return out;
}

//"👍" はそのまま、サーバーの絵文字 (<:name:id>・name:id) は name:id。読めなければ nullopt
std::optional<std::string> reaction_of(const std::string& text) {
	if (text.find(':') == std::string::npos) return lapilli::url::encode_uri_component(text);
	auto inner = std::string_view(text);
	if (inner.starts_with('<')) inner.remove_prefix(1);
	if (inner.ends_with('>')) inner.remove_suffix(1);
	if (inner.starts_with("a:")) inner.remove_prefix(2);
	else if (inner.starts_with(':')) inner.remove_prefix(1);
	const auto colon = inner.find(':');
	if (colon == std::string_view::npos) return std::nullopt;
	const auto name = inner.substr(0, colon);
	const auto id = inner.substr(colon + 1);
	const bool word = name.size() >= 2 && name.size() <= 32 && is_code(name) && name.find_first_of(".-") == std::string_view::npos;
	if (!word || id.size() < 17 || !notify::is_snowflake(id)) return std::nullopt;
	return std::string(name) + ":" + std::string(id);
}

bool is_writable(const teams::Channel& channel) {
	return channel.is(ChannelType::text) || channel.is(ChannelType::announcement) || channel.is_thread();
}

bool of_guild(const Json& data, const std::string& guild_id) { return data.is_object() && text_of(data, "guild_id") == guild_id; }

} // namespace

DiscordGuild::DiscordGuild(std::shared_ptr<const notify::DiscordRest> rest, Options options)
	: rest_(std::move(rest)), guild_(rest_, options.guild_id), options_(std::move(options)) {}

const teams::Channel* DiscordGuild::Snapshot::find(const std::string& id) const {
	for (const auto* list : {&channels, &threads}) {
		const auto it = std::find_if(list->begin(), list->end(), [&](const teams::Channel& channel) { return channel.id == id; });
		if (it != list->end()) return &*it;
	}
	return nullptr;
}

Json DiscordGuild::call(const std::string& method, const std::string& path, const std::optional<Json>& body, const std::string& reason) const {
	const auto result = rest_->call(method, path, body, reason);
	if (!result.ok) throw DiscordError(result);
	return result.body.value_or(Json(nullptr));
}

std::shared_ptr<const DiscordGuild::Snapshot> DiscordGuild::snapshot() {
	const std::lock_guard one(fetching_);
	std::uint64_t seen = 0;
	{
		const std::lock_guard lock(mutex_);
		if (snapshot_ && fresh(snapshot_->at, kCacheMs)) return snapshot_;
		seen = changes_;
	}
	const auto at = options_.now_ms();
	auto taken = std::make_shared<const Snapshot>(Snapshot{guild_.info(), guild_.channels(), guild_.active_threads(), at});
	const std::lock_guard lock(mutex_);
	if (seen == changes_) snapshot_ = taken;
	return taken;
}

std::optional<teams::Member> DiscordGuild::guild_member(const std::string& user_id) {
	std::uint64_t seen = 0;
	{
		const std::lock_guard lock(mutex_);
		if (const auto it = members_.find(user_id); it != members_.end() && fresh(it->second.at, kCacheMs)) return it->second.value;
		seen = changes_;
	}
	const auto at = options_.now_ms();
	std::optional<teams::Member> found;
	try {
		found = guild_.member(user_id);
	} catch (const DiscordError& error) {
		if (!error.unknown_member() && error.code != kUnknownUser) throw;
	}
	const std::lock_guard lock(mutex_);
	if (seen == changes_) members_[user_id] = {found, at};
	return found;
}

bool DiscordGuild::in_thread(const std::string& thread_id, const std::string& user_id) {
	const auto key = std::pair(thread_id, user_id);
	std::uint64_t seen = 0;
	{
		const std::lock_guard lock(mutex_);
		if (const auto it = thread_members_.find(key); it != thread_members_.end() && fresh(it->second.at, kCacheMs)) return it->second.value;
		seen = changes_;
	}
	const auto at = options_.now_ms();
	const auto result = rest_->call("GET", "/channels/" + thread_id + "/thread-members/" + user_id, std::nullopt);
	if (!result.ok && result.status != 404) throw DiscordError(result);
	const std::lock_guard lock(mutex_);
	if (seen == changes_) thread_members_[key] = {result.ok, at};
	return result.ok;
}

std::string DiscordGuild::bot_user_id() {
	{
		const std::lock_guard lock(mutex_);
		if (bot_user_id_) return *bot_user_id_;
	}
	auto id = guild_.bot_user_id();
	const std::lock_guard lock(mutex_);
	bot_user_id_ = id;
	return id;
}

//履歴の投稿には member が付かないので、全員の表示名を覚えておく。読めなければ利用者の名前のまま見せる
std::map<std::string, std::string> DiscordGuild::display_names() {
	{
		const std::lock_guard lock(mutex_);
		if (!names_.value.empty() && fresh(names_.at, kNamesMs)) return names_.value;
	}
	std::map<std::string, std::string> names;
	try {
		for (const auto& member : guild_.members()) names[member.user_id] = member.display_name();
	} catch (const std::exception&) {
	}
	const std::lock_guard lock(mutex_);
	names_ = {names, options_.now_ms()};
	return names;
}

std::optional<teams::Channel> DiscordGuild::channel(const std::string& channel_id) {
	const auto known = snapshot();
	if (const auto* found = known->find(channel_id)) return is_writable(*found) ? std::optional(*found) : std::nullopt;
	//閉じたスレッドは写しに無い
	try {
		auto found = guild_.channel(channel_id);
		if (found && is_writable(*found)) return found;
	} catch (const DiscordError& error) {
		if (error.code != kMissingAccess) throw;
	}
	return std::nullopt;
}

teams::Channel DiscordGuild::require_channel(const std::string& channel_id) {
	auto found = channel(channel_id);
	if (!found) throw HubError(ErrorCode::not_found, "channel not found in GLab");
	return std::move(*found);
}

std::optional<Member> DiscordGuild::member(const std::string& user_id) {
	return guarded([&]() -> std::optional<Member> {
		const auto found = guild_member(user_id);
		if (!found) return std::nullopt;
		return Member{user_id, found->display_name(), avatar_url(*found, options_.guild_id)};
	});
}

std::vector<Json> DiscordGuild::channels() {
	return guarded([&] {
		const auto known = snapshot();
		std::vector<Json> out;
		const auto add = [&](const teams::Channel& channel, const char* kind) {
			out.push_back(Json{{"id", channel.id}, {"name", channel.name}, {"parentId", org::or_null(channel.parent_id)}, {"kind", kind}});
		};
		for (const auto& channel : known->channels) {
			if (channel.is(ChannelType::text)) add(channel, "text");
			if (channel.is(ChannelType::announcement)) add(channel, "announcement");
		}
		for (const auto& thread : known->threads) {
			const auto* parent = thread.parent_id ? known->find(*thread.parent_id) : nullptr;
			add(thread, parent && parent->is(ChannelType::forum) ? "forum_post" : "thread");
		}
		return out;
	});
}

std::optional<ChannelAccess> DiscordGuild::access(const std::string& user_id, const std::string& channel_id) {
	return guarded([&]() -> std::optional<ChannelAccess> {
		const auto target = channel(channel_id);
		if (!target) return std::nullopt;
		const auto who = guild_member(user_id);
		if (!who) return ChannelAccess{};
		const auto known = snapshot();
		//スレッドの権限は親のチャンネルで決まる
		const bool thread = target->is_thread();
		const auto* place = !thread ? &*target : target->parent_id ? known->find(*target->parent_id) : nullptr;
		if (!place) return ChannelAccess{};
		const auto bits = place->permissions_of(known->info, user_id, who->roles);
		const auto has = [bits](std::uint64_t bit) { return (bits & bit) != 0; };
		if (target->is(ChannelType::private_thread) && !has(permission::manage_threads) && !in_thread(channel_id, user_id)) return ChannelAccess{};
		return ChannelAccess{has(permission::view_channel), has(permission::read_message_history),
			has(thread ? permission::send_messages_in_threads : permission::send_messages) && !(thread && target->locked), has(permission::add_reactions)};
	});
}

std::vector<Json> DiscordGuild::messages(const std::string& channel_id, const std::optional<std::string>& before, int limit) {
	return guarded([&] {
		const auto target = require_channel(channel_id);
		const auto rows = call("GET", "/channels/" + target.id + "/messages?limit=" + std::to_string(std::clamp(limit, 1, 50)) + (before ? "&before=" + *before : ""));
		const auto names = display_names();
		std::vector<Json> out;
		for (const auto& row : rows) out.push_back(message_summary(row, names));
		return out;
	});
}

std::optional<std::string> DiscordGuild::post_by_webhook(const teams::Channel& target, const Member& member, const std::string& content) {
	try {
		const auto known = snapshot();
		const auto* place = target.is_thread() ? (target.parent_id ? known->find(*target.parent_id) : nullptr) : &target;
		if (!place) return std::nullopt;
		const auto me = bot_user_id();
		const auto bot = guild_member(me);
		if (!bot || (place->permissions_of(known->info, me, bot->roles) & permission::manage_webhooks) == 0) return std::nullopt;
		const auto path = "/channels/" + place->id + "/webhooks";
		Json hook;
		for (const auto& row : call("GET", path)) {
			if (text_of(row, "name") == kWebhookName && text_of(row.value("user", Json::object()), "id") == me && text_of(row, "token")) {
				hook = row;
				break;
			}
		}
		if (hook.is_null()) hook = call("POST", path, Json{{"name", kWebhookName}}, "GLab-UnityHub: Unity からの投稿");
		const auto sent = call("POST",
			"/webhooks/" + hook.at("id").get<std::string>() + "/" + hook.at("token").get<std::string>() + "?wait=true" + (target.is_thread() ? "&thread_id=" + target.id : ""),
			Json{{"content", content}, {"username", js_slice(member.display_name + " (Unity)", 0, 80)}, {"avatar_url", member.avatar_url}, {"allowed_mentions", no_mentions()}});
		return text_of(sent, "id");
	} catch (const std::exception&) {
		//Bot の投稿に落とす
		return std::nullopt;
	}
}

std::string DiscordGuild::post_as(const Member& member, const std::string& channel_id, const std::string& content, const std::optional<std::string>& reply_to) {
	return guarded([&] {
		const auto target = require_channel(channel_id);
		//webhook は返信にできない
		if (!reply_to) {
			if (const auto id = post_by_webhook(target, member, content)) return *id;
		}
		Json message{{"content", unity_prefixed(member.display_name, content)}, {"allowed_mentions", no_mentions()}};
		if (reply_to) message["message_reference"] = Json{{"message_id", *reply_to}, {"fail_if_not_exists", false}};
		return guild_.send(target.id, message).at("id").get<std::string>();
	});
}

void DiscordGuild::react(const std::string& channel_id, const std::string& message_id, const std::string& emoji) {
	guarded([&] {
		const auto target = require_channel(channel_id);
		const auto reaction = reaction_of(emoji);
		if (!reaction) throw HubError(ErrorCode::invalid_request, "unknown emoji");
		try {
			call("PUT", "/channels/" + target.id + "/messages/" + message_id + "/reactions/" + *reaction + "/@me");
		} catch (const DiscordError& error) {
			if (error.code == notify::kDiscordUnknownMessage) throw HubError(ErrorCode::not_found, "message not found");
			if (error.code == kUnknownEmoji) throw HubError(ErrorCode::invalid_request, "unknown emoji");
			throw;
		}
	});
}

std::vector<LogLink> DiscordGuild::upload_logs(const std::string& title, const Member& reporter, const std::vector<LogFile>& files) {
	if (!options_.bug_report_channel_id) throw HubError(ErrorCode::upstream_unavailable, "glabUnityHub.bugReportChannelId is not configured");
	return guarded([&] {
		const auto target = channel(*options_.bug_report_channel_id);
		if (!target) throw HubError(ErrorCode::upstream_unavailable, "bug report channel is not available");
		std::vector<lapilli::http::FormPart> parts;
		for (const auto& file : files) parts.push_back({"files[" + std::to_string(parts.size()) + "]", file.name, "application/octet-stream", file.content});
		const Json message{{"content", "🐞 Melpomene のログ: " + js_slice(title, 0, 200) + " (" + reporter.display_name + " / Unity)"}, {"allowed_mentions", no_mentions()}};
		const auto sent = rest_->call_multipart("POST", "/channels/" + target->id + "/messages", message, std::move(parts));
		if (!sent.ok || !sent.body) throw DiscordError(sent);
		std::vector<LogLink> out;
		for (const auto& file : sent.body->at("attachments")) out.push_back({file.at("filename").get<std::string>(), file.at("url").get<std::string>()});
		return out;
	});
}

void DiscordGuild::notify_overseas(const OverseasNotice& n) {
	if (!options_.notify_user_id) return;
	guarded([&] {
		const auto dm = call("POST", "/users/@me/channels", Json{{"recipient_id", *options_.notify_user_id}});
		guild_.send(dm.at("id").get<std::string>(),
			Json{{"content", std::string("🌏 GLab-UnityHub: 許可国外からの接続 (") + (n.blocked ? "遮断" : "監視のみ") + ")\n- 利用者: <@" + n.user_id + "> (トークン: " +
						n.token_label.value_or("ラベルなし") + ")\n- 国: " + n.country.value_or("不明") + " / 送信元: " + n.masked_ip.value_or("不明") + "\n- 方針: " + n.policy +
						"。 同じトークン・同じ国の通知は 1 時間に 1 回まで。"},
				{"allowed_mentions", no_mentions()}});
	});
}

void DiscordGuild::observe(const notify::GatewayDispatch& event) {
	const auto& type = event.type;
	const bool of_server = type.starts_with("CHANNEL_") || type.starts_with("THREAD_") || type.starts_with("GUILD_ROLE_") || type == "GUILD_UPDATE";
	const bool of_member = type.starts_with("GUILD_MEMBER_");
	if ((!of_server && !of_member) || !(of_guild(event.data, options_.guild_id) || (type == "GUILD_UPDATE" && text_of(event.data, "id") == options_.guild_id))) return;
	const std::lock_guard lock(mutex_);
	++changes_;
	if (of_server) {
		snapshot_.reset();
		thread_members_.clear();
		return;
	}
	const auto user = text_of(event.data.value("user", Json::object()), "id").value_or("");
	members_.erase(user);
	if (type == "GUILD_MEMBER_REMOVE") names_.value.erase(user);
	else if (!names_.value.empty()) names_.value[user] = teams::parse_member(event.data).display_name();
}

std::optional<MessageEvent> DiscordGuild::message_of(const notify::GatewayDispatch& event) const {
	if (event.type != "MESSAGE_CREATE" || !of_guild(event.data, options_.guild_id)) return std::nullopt;
	return MessageEvent{text_of(event.data, "channel_id").value_or(""), message_summary(event.data, {})};
}

std::optional<std::string> DiscordGuild::departed_user(const notify::GatewayDispatch& event) const {
	if (event.type != "GUILD_MEMBER_REMOVE" || !of_guild(event.data, options_.guild_id)) return std::nullopt;
	return text_of(event.data.value("user", Json::object()), "id");
}

} // namespace concordia::unity_hub
