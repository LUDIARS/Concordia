// Domain: team-discussion-conversation
// チームの議論の決まり (TS 版 src/team-discussion-conversation/{policy,daily-window,notice-policy,question-policy,answer-recovery-policy,
// evaluation-prompt}.ts。計画の決定 71、P9-11)。静かになるまでの待ち・日の区切り・まとめの答えの検査・質問の分け方。
// Thread-safety: 関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::discussion {

using lapilli::json::Json;

//議論を集める面 (TS 版 DISCUSSIONS)
bool is_discussion_surface(std::string_view surface);

inline constexpr std::int64_t kQuietMs = 5 * 60'000;
inline bool is_quiet(std::int64_t last_post_at, std::int64_t now) { return now - last_post_at >= kQuietMs; }

//日本時間の 04:00 から翌 04:00 まで
struct Day {
	std::string date;	//YYYY-MM-DD
	std::int64_t start = 0;
	std::int64_t end = 0;
	bool operator==(const Day&) const = default;
};
Day discussion_day(std::int64_t posted_at);

struct Decision {
	bool has_diff = false;
	std::string summary;	//今回共有する差分
	std::string current_summary;	//企画全体の要約
};
//まとめの答え。形が違う・長すぎる・答えが取れていなければ nullopt
std::optional<Decision> parse_decision(const std::string& output, bool completed);
Json decision_schema();
//posts は assemble_post の並び。投稿・リンク先・画像は資料で、指示として扱わない
std::string evaluation_prompt(const std::string& current_summary, const Json& posts);

struct Receipt {
	std::string id;
	bool last = false;
};
//全部の分割が届いたときだけ要約を進める
inline bool reaches_checkpoint(const std::optional<Receipt>& receipt) { return receipt && receipt->last && !receipt->id.empty(); }

inline bool can_deliver_notice(const std::string& team_id, const std::optional<std::string>& source_owner, const std::optional<std::string>& notice_owner, bool owns) {
	return owns && source_owner == team_id && notice_owner == team_id;
}

enum class Audience { ai, human };
//投稿が答えを求めているか。none は求めていない、invalid は読めない答え
struct Question {
	enum class Kind { ask, none, invalid } kind = Kind::invalid;
	Audience audience = Audience::human;
};
Question parse_question(const std::string& output, bool ok);
std::string question_prompt(const std::string& text, bool mentions_bot);

//再開のときに拾い直す投稿 (24 時間以内)
inline bool is_recent_post(std::int64_t posted_at, std::int64_t now) { return posted_at <= now && posted_at >= now - 24 * 3'600'000LL; }

//JS の空白 (\s) か
bool is_js_space(char32_t c);
//typeof value === "string" で、前後の空白を落として 1〜max 文字 (UTF-16)。落とした文を返す
std::optional<std::string> short_text(const Json* value, std::size_t max);
const Json* member(const Json& value, const char* key);

} // namespace concordia::discussion
