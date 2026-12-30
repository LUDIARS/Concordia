// Domain: state-mirror
// 子から受けた状態の写し (spec/feature/state-mirror.md)。持つのは最新の写しと、見た時刻だけ。正本は各サービスにある。
//   state_mirror_streams   出どころ 1 つ (環境・子・サービス) の、受けた所までの番号と様子
//   state_mirror_receipts  受けた番号と中身の印 (最近の分)
//   state_mirror_items     写し
//   state_mirror_staging   取り直しの途中の物。最後の部分まで届くまで、写しに混ぜない
//   state_mirror_events    欠番・食い違いの記録
// ここから、承認・実行・再起動は起きない。
// Thread-safety: thread-safe (org::Store の mutex と BEGIN IMMEDIATE)。DB を使えなければ throw し、番号を進めない
#pragma once
#include "org/store.hpp"
#include "state_mirror/envelope.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace concordia::state_mirror {

inline constexpr std::int64_t kFreshMs = 90'000;	//Revisor。子が 30 秒ごとに送る確かめの 3 回分
inline constexpr std::int64_t kClockSlackMs = 60'000;	//これより先の時刻は信じない
inline constexpr std::int64_t kKeepRemovedMs = 30LL * 24 * 60 * 60 * 1000;
inline constexpr std::int64_t kKeepEventsMs = 90LL * 24 * 60 * 60 * 1000;

void ensure_schema(lapilli::sqlite::Database& db);

//接続で確かめた相手。封筒の名乗りは、これとの照合にだけ使う
struct Sender {
	std::string environment_id;
	std::string worker_id;
	std::int64_t generation = 0;
};

class Mirror {
public:
	Mirror(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms);

	//state.put 1 つ。答えは { accepted, sequence, resync, reason? }
	//  accepted  写しに当てた、または前に当てた物と同じ
	//  resync    続きからは受けられない。子は新しい epoch で全部を送り直す
	Json receive(const Sender& sender, std::string_view text);

	//写しの全部。出どころごとに { environmentId, workerId, source, collection, stale, clockAhead, observedAt, receivedAt, unreadable, items }
	//collection は current・syncing・conflict。値の新しさ (stale) とは別の欄にする
	Json view();

private:
	org::Store store_;
	std::function<std::int64_t()> now_ms_;
};

} // namespace concordia::state_mirror
