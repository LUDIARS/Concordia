// Domain: parttimer-review-scheduling
// 定時ジョブを外部エージェントへ回すときの判断と文 (TS 版 src/scheduler/agent-dispatch-policy.ts・agent-jobs/result-post.ts・
// agent-instructions/instruction-{policy,posts}.ts の写し)。送り直しの決まりは C++ 版だけ (計画の決定 71「定時ジョブはリトライで」)。
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::cron {

using lapilli::json::Json;

inline constexpr std::string_view kDedupePrefix = "cron:";
inline constexpr std::int64_t kDefaultLimitMinutes = 180;
inline constexpr std::int64_t kMaxLimitMinutes = 7 * 24 * 60;
inline constexpr std::int64_t kAckWaitMs = 30 * 60'000;	//受領から結果までの待ち (TS 版 ACK_REDELIVERY_MS)
inline constexpr std::int64_t kRetentionMs = 90 * 86'400'000LL;
inline constexpr int kMaxSends = 3;	//最初の 1 回を含む
inline constexpr std::string_view kGiveUpSummary = "送り直しても結果が返らなかったため失敗として閉じた";

const std::vector<std::string>& agents();	//dots・duet・muse・grok・gemini
bool is_agent(std::string_view name);
struct AgentChoice {
	std::optional<std::string> agent;	//無しは「宛先なし」
	std::string error;	//空なら読めた
};
AgentChoice parse_agent(const Json& raw);

std::string dedupe_key(std::string_view job, std::string_view target, std::int64_t fired_at);
std::string scrub_text(std::string text);	//メールアドレス・トークンらしい値・URL の資格情報を伏せる
Json scrub(const Json& value);
//params を 8000 バイトに収める。data の一番大きい配列の末尾から落とし、件数を data.truncated に入れる
Json fit_params(const Json& envelope, Json data, std::size_t limit = 8000);

std::string iso_seconds(std::int64_t ms);
std::string canonical_json(const Json& value);	//鍵の順によらない
std::string clip(std::string_view text, std::size_t max, std::string_view tail = "…");	//コードポイントで数える

//送った回数ごとの待ちは、上限の 1/6・2/6・3/6 (既定で 30・60・90 分)
enum class Next { wait, resend, give_up };
struct Delivery {
	int sends = 1;
	std::int64_t last_sent_at = 0;
	std::optional<std::int64_t> acked_at;	//受領したまま結果が無い
};
std::int64_t deadline(const Delivery& delivery, std::int64_t limit_minutes);
Next judge(const Delivery& delivery, std::int64_t now, std::int64_t limit_minutes);

std::string neutralize_line(std::string_view text, std::size_t max);	//1 行にして切り、メンションとリンクを崩す
std::string agent_label(std::string_view agent);
struct ResultView {
	std::string title;
	std::string agent;
	std::string status;	//done・failed
	std::string summary;
	Json detail;
	std::string id;
	bool application = false;
};
std::string result_post(std::string_view kind, const ResultView& view);
std::string give_up_post(const Json& row, int sends);	//row は指令の行
std::string prepare_failure_post(std::string_view title, std::string_view job, int tries);

} // namespace concordia::cron
