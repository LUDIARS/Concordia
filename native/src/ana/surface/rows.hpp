// Domain: ana-engine
// 実行、判断、カードの 1 件ずつの中身。画面の本文 (views.cpp)、カード (cards.cpp)、窓の無い行動に分けた試作 (board_monad.cpp) が、同じ物を使う。
// 渡した値だけから作る。引けなかった物は nullptr。
#pragma once
#include "ana/ledger/records.hpp"
#include "control_cards/card.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::ana::surface {

//空の文と、無い時刻は載せない
void put(Json& out, const char* key, const std::string& value);
void put_time(Json& out, const char* key, const std::optional<std::int64_t>& value);
//頼む内容の 1 項目ずつ。値は文字列にして、画面がそのまま文字として出せるようにする
Json request_rows(const Json& args);

//実行の一覧の 1 行
Json run_row(const Run& run, const Work* work, const FlowDefinition* flow, bool late);
//判断の 1 行。flow は、答えを待っている判断の、答えると何が起きるかと、頼む内容に使う
Json decision_row(const Decision& decision, const Run& run, const Work* work, const FlowDefinition* flow, const Action* action);

//開いている判断のカードと、人の対応が要る実行のカード
control_cards::CardSourceItem decision_card(const Decision& decision, const Run& run, const Work& work, const FlowDefinition& flow, const FlowState& state, const Action* action, const std::string& web_base);
control_cards::CardSourceItem attention_card(const Run& run, const Work& work, const FlowState& state, bool late, const std::string& web_base);
//人に見える所が同じか
bool same_item(const control_cards::CardSourceItem& a, const control_cards::CardSourceItem& b);

} // namespace concordia::ana::surface
