// Domain: event-feed
// 出来事を 1 本の続き番号で並べる台帳 (spec/feature/event-feed.md)。元の台帳は読むだけで、書くのは次の 2 つの表だけ。
//   event_feed        出来事。足すだけで、書き換えない。保存期間と件数の上限を超えた分は消す
//   event_feed_marks  前に見た様子 (動いている走行・サービスの上げ下げ・開いたカードと PR) と、元の台帳をどこまで読んだか
// 元の台帳は機能ごとに分かれ、番号も別々なので、「前に読んだ所から後」を 1 つの印で言えない。走行とサービスは、過去そのものが残っていない。
// 表を作った時より前の出来事は、さかのぼって足さない。
// Thread-safety: thread-safe (org::Store が 1 本にする)。再入: 呼び返しは無い
#pragma once
#include "event_feed/event.hpp"
#include "hub/hub_board.hpp"
#include "nexus/intake.hpp"
#include "org/store.hpp"
#include "pr/revisor.hpp"

#include <lapilli/sqlite.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::event_feed {

inline constexpr std::int64_t kDefaultKeepDays = 30;
inline constexpr std::int64_t kMaxRows = 50'000;

struct Turn;	//turn.hpp

void ensure_schema(lapilli::sqlite::Database& db);

//サービス 1 つの、今の様子。up が無ければ分からない (前の様子のまま変えない)
struct ServiceSight {
	std::string site;	//拠点 ID。Hub の物は空
	std::string code;
	std::string name;
	std::optional<bool> up;
	std::int64_t at = 0;	//見た時刻
	bool quiet = false;	//ほかの出どころが同じサービスを見ている。様子だけ覚えて、出来事にしない
};

//見せてよい範囲。呼ぶ側が先に決める
struct Audience {
	hub::Viewer viewer;
	std::optional<std::vector<std::string>> sites;	//見てよい拠点。nullopt は全部
	std::set<Origin> origins;	//見てよい出どころ。own_site と card_owner の物は、さらに行ごとに絞る
};

//続き番号の印。作った時刻を頭に付けるので、表を作り直した後の古い印は合わない
struct Cursor {
	std::int64_t born = 0;
	std::int64_t seq = 0;
	[[nodiscard]] std::string text() const;
};
std::optional<Cursor> parse_cursor(std::string_view text);

struct Row {
	std::int64_t seq = 0;
	Event event;
	std::optional<std::string> title;	//カードの文 (読む時に元の表から引いた物)
	std::optional<std::string> card_kind;
};
struct Page {
	std::vector<Row> rows;	//起きた時刻の新しい順
	Cursor cursor;	//次に渡す印
	bool more = false;	//印の後に、まだ読んでいない分がある
	bool continued = true;	//false は、印から続けられなかった。rows は最近の分
};

class Ledger {
public:
	struct Options {
		std::int64_t keep_days = kDefaultKeepDays;
		std::int64_t hook_keep_days = kDefaultKeepDays;	//フックの記録の保存期間。短い方に合わせる
		std::int64_t max_rows = kMaxRows;
	};
	Ledger(lapilli::sqlite::Database db, Options options, std::int64_t now_ms);

	//元の台帳 1 つから、増えた分を写す
	struct Follower {
		Origin origin = Origin::cards;
		void (*run)(Turn& turn) = nullptr;
	};
	static const std::vector<Follower>& followers();
	void follow(const Follower& follower, std::int64_t now_ms);
	//ほかの接続が DB に書いたか (前に聞いた時から)
	bool moved();

	//拠点から届いた走行の報告。ignored は、古いので観測の写しに入らなかった走行
	void observe_sessions(const std::string& site, const nexus::ObservationReport& report, const std::vector<std::string>& ignored, std::int64_t now_ms);
	//失効した拠点の走行を残さない (観測の写しと同じ)
	void forget_site(const std::string& site);
	void observe_services(Origin by, const std::vector<ServiceSight>& sights, std::int64_t now_ms);
	void observe_reviews(const std::vector<pr::LocalPr>& prs, std::int64_t now_ms);

	//after が無ければ最近の limit 件。あれば、その後の古い方から limit 件
	Page read(const Audience& audience, const std::optional<Cursor>& after, std::int64_t limit, std::int64_t now_ms);
	std::int64_t sweep(std::int64_t now_ms);	//消した件数

private:
	void turn(std::int64_t now_ms, const std::function<void(Turn&)>& run);

	Options options_;
	org::Store store_;
	std::int64_t born_ = 0;
	std::int64_t version_ = -1;	//moved だけが使う。呼ぶのは 1 本の糸
};

} // namespace concordia::event_feed
