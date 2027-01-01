// Domain: http-interface
// 管制カードに、見ている人がここで答えられるか・どう答えるか (spec/feature/declarative-ui.md 第 5 章)。画面がカードの出所の名前から推し量らないように、一覧の答えに付ける。
//   {kind:"text", who} 文で答える・{kind:"options", who, options:[{label, confirm?}]} 選んで答える・{kind:"none", why} ここでは答えられない
// 決まりは、答えを受ける口 (nexus_routes の handle_card_answer・taskflow_routes の handle_triage_answer) と同じ。許すかどうかは、その口がもう一度確かめる。
// Thread-safety: 純関数だけ
#pragma once
#include "control_cards/card.hpp"
#include "hub/hub_board.hpp"

#include <lapilli/json.hpp>

namespace concordia::http {

lapilli::Json card_answer_way(const control_cards::ControlCard& card, const hub::Viewer& viewer);

} // namespace concordia::http
