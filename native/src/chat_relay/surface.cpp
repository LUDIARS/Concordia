// Domain: discord-chat-relay
#include "chat_relay/surface.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::chat_relay {

using lapilli::Json;

namespace {

//Discord の epoch (2015-01-01T00:00:00.000Z)
constexpr std::int64_t kDiscordEpochMs = 1420070400000;
//覚えるチャンネルの上限。超えたら忘れ直す (知らないチャンネルは REST で読み直す)
constexpr std::size_t kMaxPlaces = 20000;

std::optional<std::string> string_at(const Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

bool is_thread_type(const Json& channel) {
	const auto type = channel.find("type");
	if (type == channel.end() || !type->is_number_integer()) return false;
	const auto value = type->get<std::int64_t>();
	return value == 10 || value == 11 || value == 12;
}

//discord.js の NonSystemMessageTypes (Default・Reply・ChatInputCommand・ContextMenuCommand) 以外はシステムメッセージ
bool is_system_type(std::int64_t type) {
	return type != 0 && type != 19 && type != 20 && type != 23;
}

NoticeEmbed embed_text(const Json& embed) {
	NoticeEmbed out;
	out.title = string_at(embed, "title");
	out.description = string_at(embed, "description");
	if (embed.is_object()) {
		const auto fields = embed.find("fields");
		if (fields != embed.end() && fields->is_array()) {
			for (const auto& field : *fields) {
				out.fields.push_back(NoticeEmbedField{string_at(field, "name").value_or(""), string_at(field, "value").value_or("")});
			}
		}
	}
	return out;
}

bool any_channels(const std::vector<Target>& targets, bool notice) {
	return std::any_of(targets.begin(), targets.end(), [notice](const Target& target) {
		return target.enabled && !(notice ? target.notice_channel_ids : target.channel_ids).empty();
	});
}

std::string status_suffix(const std::optional<int>& status) {
	return status ? " status=" + std::to_string(*status) : std::string();
}

} // namespace

std::int64_t snowflake_ms(std::string_view id) {
	std::uint64_t value = 0;
	const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), value);
	if (error != std::errc() || end != id.data() + id.size() || id.empty()) return 0;
	return static_cast<std::int64_t>(value >> 22) + kDiscordEpochMs;
}

std::optional<SurfaceMessage> parse_message_create(const Json& data) {
	if (!data.is_object()) return std::nullopt;
	SurfaceMessage out;
	const auto id = string_at(data, "id");
	const auto channel = string_at(data, "channel_id");
	const auto author_it = data.find("author");
	if (!id || !channel || author_it == data.end() || !author_it->is_object()) return std::nullopt;
	const Json& author = *author_it;
	const auto author_id = string_at(author, "id");
	if (!author_id) return std::nullopt;
	out.id = *id;
	out.channel_id = *channel;
	out.guild_id = string_at(data, "guild_id");
	out.content = string_at(data, "content").value_or("");
	out.webhook_id = string_at(data, "webhook_id");
	std::int64_t type = 0;
	if (const auto it = data.find("type"); it != data.end() && it->is_number_integer()) type = it->get<std::int64_t>();
	out.system = is_system_type(type);
	out.author_id = *author_id;
	if (const auto it = author.find("bot"); it != author.end() && it->is_boolean()) out.author_bot = it->get<bool>();
	std::optional<std::string> nick;
	if (const auto it = data.find("member"); it != data.end() && it->is_object()) nick = string_at(*it, "nick");
	out.author_display_name = nick ? *nick : string_at(author, "global_name").value_or(string_at(author, "username").value_or(""));
	if (const auto it = data.find("mentions"); it != data.end() && it->is_array()) {
		for (const auto& user : *it) {
			if (const auto mention = string_at(user, "id")) out.mention_ids.push_back(*mention);
		}
	}
	if (const auto it = data.find("embeds"); it != data.end() && it->is_array()) {
		for (const auto& embed : *it) {
			if (embed.is_object()) out.embeds.push_back(embed_text(embed));
		}
	}
	out.created_ms = snowflake_ms(out.id);
	return out;
}

void ChannelPlaces::remember_locked(const Json& channel) {
	const auto id = string_at(channel, "id");
	if (!id) return;
	if (parents_.size() >= kMaxPlaces && !parents_.count(*id)) parents_.clear();
	parents_[*id] = is_thread_type(channel) ? string_at(channel, "parent_id") : std::nullopt;
}

void ChannelPlaces::remember(const Json& channel) {
	std::lock_guard lock(mutex_);
	remember_locked(channel);
}

void ChannelPlaces::forget(const std::string& channel_id) {
	std::lock_guard lock(mutex_);
	parents_.erase(channel_id);
}

std::size_t ChannelPlaces::size() const {
	std::lock_guard lock(mutex_);
	return parents_.size();
}

std::optional<std::optional<std::string>> ChannelPlaces::find(const std::string& channel_id) const {
	std::lock_guard lock(mutex_);
	const auto it = parents_.find(channel_id);
	if (it == parents_.end()) return std::nullopt;
	return it->second;
}

void ChannelPlaces::observe(const std::string& type, const Json& data) {
	if (!data.is_object()) return;
	if (type == "GUILD_CREATE") {
		if (string_at(data, "id") != guild_id_) return;
		std::lock_guard lock(mutex_);
		for (const char* key : {"channels", "threads"}) {
			const auto list = data.find(key);
			if (list == data.end() || !list->is_array()) continue;
			for (const auto& channel : *list) remember_locked(channel);
		}
		return;
	}
	if (string_at(data, "guild_id") != guild_id_) return;
	if (type == "CHANNEL_CREATE" || type == "CHANNEL_UPDATE" || type == "THREAD_CREATE" || type == "THREAD_UPDATE") {
		remember(data);
	} else if (type == "CHANNEL_DELETE" || type == "THREAD_DELETE") {
		if (const auto id = string_at(data, "id")) forget(*id);
	} else if (type == "THREAD_LIST_SYNC") {
		const auto list = data.find("threads");
		if (list == data.end() || !list->is_array()) return;
		std::lock_guard lock(mutex_);
		for (const auto& channel : *list) remember_locked(channel);
	}
}

Json reply_body(const std::string& message_id, const std::string& content) {
	Json body = Json::object();
	body["content"] = content;
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	allowed["replied_user"] = false;
	body["allowed_mentions"] = std::move(allowed);
	//discord.js の message.reply と同じ (failIfNotExists の既定は true)
	Json reference = Json::object();
	reference["message_id"] = message_id;
	reference["fail_if_not_exists"] = true;
	body["message_reference"] = std::move(reference);
	return body;
}

Surface::Surface(SurfaceDeps deps) : deps_(std::move(deps)) {
	if (!deps_.info) deps_.info = [](const std::string&) {};
	if (!deps_.warn) deps_.warn = [](const std::string&) {};
	if (!deps_.is_session_channel) deps_.is_session_channel = [](const std::string&) { return false; };
	if (!deps_.bot_user_id) deps_.bot_user_id = [] { return std::optional<std::string>(); };
	if (!deps_.parent_of) deps_.parent_of = [](const std::string&) { return std::optional<std::string>(); };
}

bool Surface::is_notice(const SurfaceMessage& message) const {
	return is_notice_author(NoticeAuthorFacts{message.author_id, message.author_bot, message.webhook_id, message.system}, deps_.bot_user_id());
}

void Surface::handle(const SurfaceMessage& message) {
	if (!message.guild_id || !deps_.service) return;
	//bot / webhook の投稿はお知らせのチャンネルで、人間の発言は発言のチャンネルで振り分ける (DCR-INV-05, 13)
	const bool notice = is_notice(message);
	if (!notice && (message.author_bot || message.webhook_id || message.system)) return;
	const auto targets = deps_.service->targets();
	//振り分け先が 1 つも無ければ、チャンネルの場所も読まない
	if (!any_channels(targets, notice)) return;
	const Place place{message.channel_id, deps_.parent_of(message.channel_id)};
	const auto route = notice ? route_notice(targets, place, deps_.is_session_channel)
		: route_chat_message(targets, place, deps_.is_session_channel);
	if (route.kind == RouteKind::conflict) {
		deps_.warn("discord chat relay target=" + route.target.name + " failure=session_channel_conflict");
		return;
	}
	if (route.kind != RouteKind::relay) return;
	if (notice) relay_notice(message, route);
	else relay_chat(message, route);
}

void Surface::relay_chat(const SurfaceMessage& message, const Route& route) {
	const auto text = lapilli::text::js_trim(message.content);
	//添付だけの発言は送らない (受け持ちはする)
	if (text.empty()) return;
	const auto bot = deps_.bot_user_id();
	ChatMessage chat;
	chat.message_id = message.id;
	chat.guild_id = *message.guild_id;
	chat.channel_id = message.channel_id;
	chat.parent_id = route.thread_id ? std::optional<std::string>(route.channel_id) : std::nullopt;
	chat.author_id = message.author_id;
	chat.author_display_name = message.author_display_name;
	chat.text = text;
	chat.mentions_bot = bot && std::find(message.mention_ids.begin(), message.mention_ids.end(), *bot) != message.mention_ids.end();
	chat.sent_at_ms = message.created_ms;
	const auto result = deps_.service->forward(chat, route);
	if (result.kind == ResultKind::duplicate) {
		deps_.info("discord chat relay target=" + result.target + " skipped=duplicate_message");
		return;
	}
	if (result.kind == ResultKind::failed) {
		deps_.warn("discord chat relay target=" + result.target + " failure=" + failure_name(result.failure) + status_suffix(result.status));
		return;
	}
	for (const auto& reply : result.replies) {
		if (!deps_.post_reply || !deps_.post_reply(message.channel_id, message.id, reply)) {
			deps_.warn("discord chat relay target=" + result.target + " failure=post_failed");
			return;
		}
	}
}

void Surface::relay_notice(const SurfaceMessage& message, const Route& route) {
	NoticeMessage notice;
	notice.message_id = message.id;
	notice.guild_id = *message.guild_id;
	notice.author_id = message.author_id;
	notice.author_display_name = message.author_display_name;
	notice.webhook_id = message.webhook_id;
	notice.text = lapilli::text::js_trim(message.content);
	notice.embeds = message.embeds;
	notice.sent_at_ms = message.created_ms;
	//本文も埋め込みの文字も無い投稿は送らない (受け持ちはする)
	if (!has_notice_content(notice.text, notice.embeds)) return;
	const auto result = deps_.service->forward_notice(notice, route);
	if (result.kind == ResultKind::duplicate) {
		deps_.info("discord chat relay target=" + result.target + " kind=notice skipped=duplicate_message");
		return;
	}
	if (result.kind == ResultKind::failed) {
		deps_.warn("discord chat relay target=" + result.target + " kind=notice failure=" + failure_name(result.failure) +
			status_suffix(result.status));
		return;
	}
	if (result.line_push) log_line_push(result.target, *result.line_push);
	for (const auto& reply : result.replies) {
		if (!deps_.post_reply || !deps_.post_reply(message.channel_id, message.id, reply)) {
			deps_.warn("discord chat relay target=" + result.target + " kind=notice failure=post_failed");
			return;
		}
	}
}

//件数と status だけ (LINE-WH-INV-30)。429 は無料枠の月間上限として名前を付ける
void Surface::log_line_push(const std::string& target, const line_webhook::NoticePushReport& report) {
	if (!report.skipped.empty()) {
		deps_.info("discord chat relay target=" + target + " line_push=skipped reason=" + report.skipped);
		return;
	}
	const std::string line = "discord chat relay target=" + target + " line_push talks=" + std::to_string(report.talks) +
		" sent=" + std::to_string(report.sent);
	if (report.failed_statuses.empty()) {
		deps_.info(line);
		return;
	}
	std::vector<std::string> statuses;
	for (const auto& status : report.failed_statuses) {
		statuses.push_back(!status ? "unreachable" : *status == 429 ? "429(monthly_limit)" : std::to_string(*status));
	}
	deps_.warn(line + " failed=" + std::to_string(report.failed_statuses.size()) + " statuses=" + lapilli::text::js_join(statuses, ","));
}

} // namespace concordia::chat_relay
