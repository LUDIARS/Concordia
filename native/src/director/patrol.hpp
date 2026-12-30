// Domain: director-patrol
// Director の状態の判定 (TS 版 src/director/{patrol,inquiry-patrol,step-card}.ts の純関数の写し。計画の決定 71)。
//   plan_patrol   進行中の工程の参照先 (委託の run・台帳のタスク) を見て、進める・止める・人へ上げるを決める
//   judge_stall   実行できる工程も動いている工程も無い案件を、続いた回数で「停滞」とみなす
//   status_card   案件の状態のカード (目標の面に 1 通)
// C++ 版は工程を起動しないので、launch は「次に動かせる工程」の判定としてだけ使う。
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::director {

using lapilli::json::Json;

inline constexpr std::int64_t kMaxRunsPerCase = 10;
inline constexpr std::int64_t kStallTicks = 4;	//30 分ごとなので、およそ 2 時間

struct CaseView {
	Json row;
	std::vector<Json> steps;
};
//[{type: advance|block|launch|escalate, caseId, …}]。並びは反映 → 起動 → 人へ上げる
//find_run は run の状態 (queued・running・completed・failed など)。無ければ nullopt
std::vector<Json> plan_patrol(const std::vector<CaseView>& cases, const std::function<std::optional<std::string>(const std::string& run_id)>& find_run);
//先の工程が全部済んでいる、最初の「待ち」の委託・実装の工程。無ければ nullptr
const Json* next_executable(const std::vector<Json>& steps);

struct Stall {
	bool stalled = false;
	std::int64_t ticks = 0;	//覚え直す回数。0 は前進があった
};
Stall judge_stall(const std::vector<Json>& steps, std::int64_t ticks);

std::string status_card(const Json& row, std::vector<Json> steps);

} // namespace concordia::director
