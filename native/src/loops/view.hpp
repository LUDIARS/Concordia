// Domain: workflow-loops
// ループの一覧と 1 件の JSON (spec/feature/workflow-loops.md 第 5 章)。
//   items   1 件ずつ。題・プロジェクトのコード・だれの番か。管理者と、公開側でない手元だけに見せる
//   counts  段ごとの件数だけ。題・人・拠点・プロジェクトの名前は 1 つも入れない。組織のほかの人に見せる形
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "loops/watcher.hpp"

#include <lapilli/json.hpp>

#include <functional>

namespace concordia::loops {

using lapilli::json::Json;

enum class Detail { items, counts };

struct ListRequest {
	Detail detail = Detail::counts;
	bool may_see_items = false;	//画面が「1 件ずつ」を出せるか
	std::optional<std::string> workflow;	//絞るとき
	//counts のとき、本人の物として 1 件ずつ足してよいか (自分の拠点のオートループ)
	std::function<bool(const Item& item)> own;
	std::int64_t now_ms = 0;
};
Json list_json(const Snapshot& snapshot, const ListRequest& request);

struct RunHistory {
	std::vector<Recorded> steps;	//古い順
	std::vector<PastLap> laps;	//古い順
};
Json run_json(const Workflow& workflow, const Tracked& row, const RunHistory& history, std::int64_t now_ms);

const Tracked* find_run(const Snapshot& snapshot, std::string_view workflow, std::string_view key);

} // namespace concordia::loops
