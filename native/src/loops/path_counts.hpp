// Domain: workflow-loops
// 通り抜ける物の、段ごとの件数を Cc の DB から数える (spec/feature/workflow-loops.md 第 4 章)。
// 最後の段は、この 30 日に終わった物だけを数える。段の並びから外れた物 (落ちた・人へ回した など) は、名前を付けて別に数える。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "loops/model.hpp"
#include "org/store.hpp"

#include <optional>
#include <string_view>

namespace concordia::loops {

inline constexpr std::int64_t kFinishedDays = 30;

//表が無ければ nullopt (その機能を使っていない)。通り抜ける物でない ID は std::invalid_argument
std::optional<Counts> count_path(org::Tx& tx, std::string_view workflow, std::int64_t now_ms);

} // namespace concordia::loops
