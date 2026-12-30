// Domain: chat-platforms
// Slack に出す文の整え方 (TS 版 src/slack/render.ts の truncateForSlack・sanitizeSlackMentions・parseSlashCommand の写し)。
//   - Slack の特別な書き方 (<!channel>・<!here>・<!everyone>・<!subteam^..>・<@U..>) を素の文字にして、誰も呼ばない
//   - C++ 版はさらに & < > を Slack の決まりどおり &amp; &lt; &gt; にする (リンクや呼び出しの書き方が一切残らない)
#pragma once
#include <string>
#include <string_view>

namespace concordia::slack {

//TS 版 MAX_TEXT と同じ (section の 3000 字に収める)
inline constexpr std::size_t kSlackTextMaxChars = 2900;

//コードポイントで max を超えたら max - 1 個に詰めて「…」(改行は残す。TS 版 truncateForSlack)
std::string truncate_for_slack(std::string_view text, std::size_t max = kSlackTextMaxChars);
//TS 版 sanitizeSlackMentions と同じ置き換え
std::string sanitize_mentions(std::string_view text);
//sanitize_mentions の後に & < > を escape する (投稿・返事に載せる文は最後にこれを通す)
std::string neutralize(std::string_view text);

struct SlashText {
	std::string sub;
	std::string args;
};
//TS 版 parseSlashCommand: 空なら help、最初の空白までを小文字にして sub
SlashText parse_slash_text(std::string_view text);
//TS 版 subFromCoCommand: `/co-stat` → "stat"。`/co-` で始まらなければ空
std::string sub_from_co_command(std::string_view command);

} // namespace concordia::slack
