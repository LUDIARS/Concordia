// Domain: discord-chat-relay
#include "chat_relay/payload.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

namespace concordia::chat_relay {

using lapilli::Json;

namespace {

Json nullable(const std::optional<std::string>& value) {
	return value ? Json(*value) : Json(nullptr);
}

bool blank(const std::optional<std::string>& value) {
	return !value || lapilli::text::js_trim(*value).empty();
}

} // namespace

Json build_chat_payload(const ChatMessage& message, const std::string& channel_id, const std::optional<std::string>& thread_id) {
	Json body = Json::object();
	body["version"] = 1;
	body["messageId"] = message.message_id;
	body["channelId"] = channel_id;
	body["threadId"] = nullable(thread_id);
	body["guildId"] = message.guild_id;
	Json author = Json::object();
	author["id"] = message.author_id;
	author["displayName"] = message.author_display_name;
	body["author"] = std::move(author);
	body["text"] = message.text;
	body["mentionsBot"] = message.mentions_bot;
	body["sentAt"] = shared::format_iso_ms(message.sent_at_ms);
	return body;
}

bool is_notice_author(const NoticeAuthorFacts& facts, const std::optional<std::string>& self_bot_user_id) {
	if (facts.system || !self_bot_user_id) return false;
	if (!facts.author_is_bot && !facts.webhook_id) return false;
	return facts.author_id != *self_bot_user_id;
}

bool has_notice_content(std::string_view text, const std::vector<NoticeEmbed>& embeds) {
	if (!lapilli::text::js_trim(text).empty()) return true;
	for (const auto& embed : embeds) {
		if (!blank(embed.title) || !blank(embed.description)) return true;
		for (const auto& field : embed.fields) {
			if (!lapilli::text::js_trim(field.name).empty() || !lapilli::text::js_trim(field.value).empty()) return true;
		}
	}
	return false;
}

Json build_notice_payload(const NoticeMessage& message, const std::string& channel_id, const std::optional<std::string>& thread_id) {
	Json body = Json::object();
	body["version"] = 1;
	body["kind"] = "notice";
	body["messageId"] = message.message_id;
	body["channelId"] = channel_id;
	body["threadId"] = nullable(thread_id);
	body["guildId"] = message.guild_id;
	Json author = Json::object();
	author["id"] = message.author_id;
	author["displayName"] = message.author_display_name;
	author["bot"] = true;
	author["webhookId"] = nullable(message.webhook_id);
	body["author"] = std::move(author);
	body["text"] = message.text;
	Json embeds = Json::array();
	for (const auto& embed : message.embeds) {
		Json item = Json::object();
		item["title"] = nullable(embed.title);
		item["description"] = nullable(embed.description);
		Json fields = Json::array();
		for (const auto& field : embed.fields) {
			Json f = Json::object();
			f["name"] = field.name;
			f["value"] = field.value;
			fields.push_back(std::move(f));
		}
		item["fields"] = std::move(fields);
		embeds.push_back(std::move(item));
	}
	body["embeds"] = std::move(embeds);
	body["sentAt"] = shared::format_iso_ms(message.sent_at_ms);
	return body;
}

lapilli::http::Headers build_relay_headers(const Target& target, std::string_view relay_token, std::size_t body_bytes) {
	lapilli::http::Headers headers{
		{"content-type", "application/json"},
		{"authorization", "Bearer " + std::string(relay_token)},
		{"x-concordia-discord-target", target.name},
		{"content-length", std::to_string(body_bytes)},
	};
	//指定が無ければ HTTP クライアントが URL のホストを入れる
	if (target.host) headers.emplace_back("host", *target.host);
	return headers;
}

} // namespace concordia::chat_relay
