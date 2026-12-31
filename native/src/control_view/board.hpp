// Domain: control-view
// 管制ビューの中身を、管制が持っている写しと記録から作る (spec/feature/control-view.md)。
//   - 順番・欠番・鮮度は state_mirror と harness_ledger が決めた物を使い、ここでは決め直さない
//   - 集まり方・検査の結果・PR 全体・予測を別の欄にし、どれも、ほかの欄の値で言い換えない
//   - 「正式合格」は作らない。Revisor が通しても、正式検収待ちと出す
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>

namespace concordia::control_view {

using lapilli::json::Json;

//mirror は state_mirror::Mirror::view()、harness は harness_ledger::Ledger::attempts()。受ける設定でなければ null
//  {synthetic, at, mirror, workers[], reviews[], harness}
//  collection は current・syncing・stale・conflict。current でない行は、最後に見えた値で、今は分からない
//  reviews の verdict は merged・closed・reviewing・version_changed・test_failed・returned・review_stopped・unverified・score_over・waiting_acceptance
//  tests の state は passed・failed・unrun・error・running・unknown
Json board(const Json& mirror, const Json& harness, std::int64_t now_ms);

} // namespace concordia::control_view
