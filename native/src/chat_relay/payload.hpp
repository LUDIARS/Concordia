// Domain: discord-chat-relay
// 転送本文と転送ヘッダ・お知らせの拾い分け (TS 版 src/discord-chat-relay/payload.ts・notice.ts・relay-headers.ts の写し。
// spec/feature/discord-chat-relay.md §転送・§お知らせチャンネル、DCR-INV-06・13・14)。
// Discord に依存しない。本文は version 1 (お知らせは kind: "notice" を足す)、キーの順は TS 版の JSON.stringify と同じ。
// ヘッダは許可リストだけ (Content-Type・Authorization・X-Concordia-Discord-Target・Content-Length・指定があれば Host)。
#pragma once
#include "chat_relay/targets.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chat_relay {

//Discord の発言から中継に要る分だけを取り出した形
struct ChatMessage {
	std::string message_id;
	std::string guild_id;
	//発言のあったチャンネル (スレッドならスレッド自身)
	std::string channel_id;
	std::optional<std::string> parent_id;
	std::string author_id;
	std::string author_display_name;
	std::string text;
	bool mentions_bot = false;
	//epoch ミリ秒 (snowflake の時刻)
	std::int64_t sent_at_ms = 0;
};

//channel_id / thread_id は振り分け (routing) の結果を使う
lapilli::Json build_chat_payload(const ChatMessage& message, const std::string& channel_id, const std::optional<std::string>& thread_id);

//投稿者のうち、お知らせかどうかの判定に使う部分
struct NoticeAuthorFacts {
	std::string author_id;
	bool author_is_bot = false;
	std::optional<std::string> webhook_id;
	bool system = false;
};

//bot / webhook の投稿で、システムメッセージでも Cc 自身の bot でもないときだけ true。
//自分の ID が分からない (READY 前) ときは拾わない (dcr-C-7)
bool is_notice_author(const NoticeAuthorFacts& facts, const std::optional<std::string>& self_bot_user_id);

struct NoticeEmbedField {
	std::string name;
	std::string value;
	bool operator==(const NoticeEmbedField&) const = default;
};

//埋め込みの文字部分だけ (画像・サムネイル・URL は持たない)
struct NoticeEmbed {
	std::optional<std::string> title;
	std::optional<std::string> description;
	std::vector<NoticeEmbedField> fields;
	bool operator==(const NoticeEmbed&) const = default;
};

struct NoticeMessage {
	std::string message_id;
	std::string guild_id;
	std::string author_id;
	std::string author_display_name;
	std::optional<std::string> webhook_id;
	std::string text;
	std::vector<NoticeEmbed> embeds;
	std::int64_t sent_at_ms = 0;
};

//本文も埋め込みの文字も無い投稿は送らない
bool has_notice_content(std::string_view text, const std::vector<NoticeEmbed>& embeds);

lapilli::Json build_notice_payload(const NoticeMessage& message, const std::string& channel_id, const std::optional<std::string>& thread_id);

//転送のヘッダ (小文字の名前)。host は指定があるときだけ (dcr-C-3)
lapilli::http::Headers build_relay_headers(const Target& target, std::string_view relay_token, std::size_t body_bytes);

} // namespace concordia::chat_relay
