// Domain: http-interface
// 出来事の一覧の口 (spec/feature/event-feed.md 第 5 章)。読むだけ。
//   GET /v1/event-feed?after=&limit=   after が無ければ最近の limit 件。あれば、その印の後の分だけ
// 見せるのは、その人が元の口 (/v1/monitor・/v1/prs・/v1/service-status・/v1/hub/services・/v1/control/cards・/v1/loops・/v1/harness/audit・
// /v1/admin/session-runs) で見られる物だけ。クライアントの鍵と個人の画面は、さらに元の口の許可 ("cards:read" など) がある物だけ。
// 旗 CONCORDIA_EVENT_FEED が切なら 503 event_feed_unavailable。
// Thread-safety: 状態を持たない (ledger が守る)。
#pragma once
#include "event_feed/view.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace concordia::http {

struct EventFeedRouteDeps {
	event_feed::Ledger* ledger = nullptr;	//無ければ旗が切
	std::set<event_feed::Origin> running;	//この Cc が記録している出どころ
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::set<event_feed::Origin>()> failing;	//いま元を読めていない出どころ
	std::function<loops::Snapshot()> loops;	//まわる物の名前を引く所。無くてよい
	std::int64_t keep_days = event_feed::kDefaultKeepDays;
	std::function<std::int64_t()> now_ms;
};

std::optional<lapilli::http::ServerResponse> handle_event_feed(const EventFeedRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
