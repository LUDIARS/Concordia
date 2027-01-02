// Domain: runtime-orchestration
// 出来事の一覧の組み立てと寿命 (spec/feature/event-feed.md)。旗 CONCORDIA_EVENT_FEED は既定で入り、"0" で切る (項目11)。
//   - Cc の DB の台帳は 10 秒ごとに見て、ほかの接続の書き込みがあった時だけ読む。Hub の表も同じ糸で見る
//   - Revisor と Excubitor は別の糸で 60 秒ごと。Revisor は、PR が変わった知らせでも読む
//   - 走行は、拠点の報告が届いた時に、その糸で見る
//   - 書くのは event_feed と event_feed_marks だけ。旗が切なら組み立てない (表も作らない)
// Thread-safety: 作る・connect・start・stop は起動と停止の糸から。review_changed と、つないだ口はどの糸からも呼べる。
#pragma once
#include "config/env.hpp"
#include "event_feed/ledger.hpp"
#include "http/routes.hpp"
#include "service_status/snapshot.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::app {

//旗が切 ("0") なら nullopt。未設定は既定で入るが、DB が無ければ静かに nullopt (安全条件)。
//明示 "1" で DB が無ければ std::runtime_error (運用者の指定を黙って落とさない)。値が誤りなら std::invalid_argument
std::optional<event_feed::Ledger::Options> read_event_feed_options(const config::Env& env, bool db_available);

struct EventFeedRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//空なら std::runtime_error
	event_feed::Ledger::Options options;
	std::function<std::vector<pr::LocalPr>()> reviews;	//Revisor の PR の一覧。空なら見ない
	std::set<event_feed::Origin> followed;	//旗が入っていて、元の台帳が増える物 (カード・ループ・フック・クラウド・GitHub)
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

class EventFeedRuntime {
public:
	explicit EventFeedRuntime(EventFeedRuntimeDeps deps);
	~EventFeedRuntime() { stop(); }

	//拠点・Hub・稼働の表・ループの口を組み終えた後に 1 度だけ
	void connect(http::RouteDeps& deps);
	void start();
	void stop();
	void review_changed() { far_.trigger(); }

	//糸を待たずに 1 回見る (テストと、糸の中から)
	void look_near();
	void look_far();

private:
	void look_at_hub(std::int64_t now_ms);
	void look_at_services(std::int64_t now_ms);
	void attempt(event_feed::Origin origin, const std::function<void()>& run);

	EventFeedRuntimeDeps deps_;
	event_feed::Ledger ledger_;
	const hub::HubBoard* board_ = nullptr;
	std::function<service_status::StatusSnapshot()> services_;
	std::int64_t read_at_ = 0;	//次の 3 つは look_near だけが使う
	std::int64_t swept_at_ = 0;
	std::map<std::string, std::int64_t> silent_;	//Hub の読み取りが届かなくなったサービスと、気付いた時刻
	std::mutex mutex_;	//下の 2 つ
	std::set<std::string> covered_;	//Excubitor が様子を言っているサービス
	std::set<event_feed::Origin> failing_;	//読めていない元。同じ記録を繰り返さない
	shared::Periodic near_;
	shared::Periodic far_;
};

} // namespace concordia::app
