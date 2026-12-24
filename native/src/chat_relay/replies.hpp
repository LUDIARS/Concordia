// Domain: discord-chat-relay
// サービスの応答本文の解釈 (TS 版 src/discord-chat-relay/replies.ts・notice-answer.ts の写し。
// spec/feature/discord-chat-relay.md §サービスの応答と Discord への投稿・§お知らせチャンネル、DCR-INV-08・15)。
// 人の発言への応答は {"replies":[{"text":"..."}]} (0〜5 件、各 text は Discord の 1 投稿に収まる 1〜2000 字)。
// お知らせへの応答は replies に linePush (省略可、0〜3 件、各 text は 1〜1000 字) を足したもの。
// 字数は TS 版の String#length (UTF-16 の単位) で数える。
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chat_relay {

inline constexpr std::size_t kMaxReplies = 5;
//Discord の 1 投稿の本文上限
inline constexpr std::size_t kMaxReplyLength = 2000;
inline constexpr std::size_t kMaxNoticeLinePush = 3;
inline constexpr std::size_t kMaxNoticeLinePushLength = 1000;

//形が違えば nullopt (呼び出し側は投稿しない)。返事が無いときは空 (dcr-C-4)
std::optional<std::vector<std::string>> parse_replies(std::string_view body);

struct NoticeAnswer {
	std::vector<std::string> replies;
	std::vector<std::string> line_push;
	bool operator==(const NoticeAnswer&) const = default;
};

//形が違えば nullopt (呼び出し側は投稿も push もしない) (dcr-C-8)
std::optional<NoticeAnswer> parse_notice_answer(std::string_view body);

} // namespace concordia::chat_relay
