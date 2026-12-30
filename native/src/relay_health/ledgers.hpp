// Domain: discord-relay-health
// Discord へ送る物の台帳 (各機能の表) から、まだ届いていない行と結果の分からない行を読む (計画の P9-16)。
// TS 版 src/discord/relay-health/stall-repo.ts はセッションの発言を読む。C++ 版にその中継は無いので、Cc 自身の送り先の表を読む。
// 見るのは今動いている機能の表だけ (止めている機能の行は、届くはずの物ではない)。読むだけで、送り直しはしない。
// 表に時刻の無い行は、ここが最初に未配達を見た時刻から数える (プロセスの中だけ)。
// Thread-safety: thread-safe
#pragma once
#include "org/store.hpp"
#include "relay_health/stall.hpp"

#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace concordia::relay_health {

//台帳を持つ機能。動いている物だけを渡す
enum class Feature { sprints, daily_goals, discussion, bounty, management, review_reports, private_rooms, knowledge };

struct LedgerReading {
	std::string id;	//"daily-goal-cards"
	std::string label;
	std::optional<std::string> channel_id;	//いちばん古い未配達の行の送り先 (表が知っているとき)
	std::vector<ExpectedMessage> undelivered;
	std::optional<std::int64_t> last_delivered_ts;	//後の物が届けば前の取りこぼしを滞りと見ない種類だけ
	bool result_unknown = false;	//送ったかどうか分からない行がある
};

class Ledgers {
public:
	Ledgers(lapilli::sqlite::Database db, std::set<Feature> active);
	std::vector<LedgerReading> read(std::int64_t now_sec);

private:
	std::set<Feature> active_;
	org::Store store_;
	std::mutex mutex_;
	std::map<std::string, std::map<std::int64_t, std::int64_t>> first_seen_;	//台帳 → 行 → epoch 秒
};

} // namespace concordia::relay_health
