// Domain: discord-relay-health
// 配達の滞りの判定・写し・知らせの文 (TS 版 src/discord/relay-health/{stall-policy,stall-snapshot,stall-notice}.ts、計画の P9-16)。
// TS 版はセッションごとに見る。C++ 版は Cc 自身の送り先ごと (台帳の種類か、台帳を持たない送信のチャンネル) に、同じ判定で見る。
// Thread-safety: 関数は thread-safe。NoticeLedger は 1 本の糸から使う
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::relay_health {

using lapilli::json::Json;

inline constexpr std::int64_t kGraceSec = 180;	//未配達をすぐ滞りと呼ばない
inline constexpr std::int64_t kWindowSec = 6 * 60 * 60;	//これより古い未配達は、今起きている滞りとは見ない
inline constexpr int kNoticeMaxAttempts = 3;
inline constexpr std::size_t kNoticeMaxLines = 10;

struct ExpectedMessage {
	std::int64_t id = 0;
	std::int64_t ts = 0;	//epoch 秒
	std::optional<std::int64_t> delivered_ts;
};

struct Judgement {
	std::string state = "ok";	//ok・pending・stalled
	std::int64_t undelivered = 0;
	std::optional<std::int64_t> oldest_id;
	std::optional<std::int64_t> oldest_ts;
	std::int64_t skipped = 0;	//後の物が届いたので滞りとは見ない件数
};

Judgement judge(std::int64_t now_sec, const std::vector<ExpectedMessage>& expected, const std::optional<std::int64_t>& last_delivered_ts);

//1 つの送り先の今の姿
struct Surface {
	std::string id;	//応答の sessionId (TS 版の形に合わせる)。"daily-goal-cards" か "channel:<ID>"
	std::string label;	//人に見せる名前。空ならチャンネルだけで示す
	std::optional<std::string> channel_id;
	std::optional<std::int64_t> last_delivered_ts;
	Judgement judged;
	Json drops = Json::array();
	std::vector<std::string> reasons;	//滞りのときだけ
};

//滞り → 猶予内 → 正常、同じ状態なら古い未配達から
void sort_surfaces(std::vector<Surface>& surfaces);
//口の応答。鍵は TS 版と同じで、送り先に label を足す
Json snapshot_json(const std::vector<Surface>& surfaces, const Json& totals, std::int64_t now_sec);
std::string notice_text(const std::vector<Surface>& surfaces, std::int64_t now_sec);

//同じ滞りを繰り返し知らせないための記録
class NoticeLedger {
public:
	//今回知らせる物。滞りでなくなった物の記録は消す
	std::vector<std::string> select(const std::vector<std::string>& stalled);
	void settle(const std::vector<std::string>& ids, bool posted);

private:
	struct Entry {
		bool notified = false;
		int attempts = 0;
	};
	std::map<std::string, Entry> entries_;
};

} // namespace concordia::relay_health
