// Domain: event-feed
// 出来事の一覧の JSON (spec/feature/event-feed.md 第 5 章)。ワークフローの名前と段の名前は、段の表 (loops/definitions) から引く。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "event_feed/ledger.hpp"
#include "loops/watcher.hpp"

#include <functional>
#include <map>
#include <string_view>

namespace concordia::event_feed {

//出どころの今の様子
enum class Source {
	on,	//見せている
	off,	//この Cc では記録していない
	not_granted,	//その画面か鍵に、元の口の許可が無い
	not_yours,	//見てよい拠点が無いか、管理者だけの物
	unreadable,	//元を読めていない。残っている分だけを見せている
};
std::string_view name_of(Source value);

//loops は、まわる物の見せる名前を引く所 (http::LoopRouteDeps::snapshot)。空でよい。もう一覧に無い物の名前は null
Json page_json(const Page& page, const std::map<Origin, Source>& sources, std::int64_t keep_days, const std::function<loops::Snapshot()>& loops);

} // namespace concordia::event_feed
