// Domain: sprint-dialogues
// スプリントの確認カードと知らせの文 (TS 版 src/discord/sprint-dialogues-card.ts。計画の決定 62、P9)
// Thread-safety: 関数だけ
#pragma once
#include "sprints/ledger.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace concordia::sprints {

//approve・reject・hold・resume・resubmit のボタンの文。それ以外は空
std::string_view choice_label(std::string_view action);

//Actio の画面の URL (origin は https://<host>)
std::string planning_url(const Json& projection, const std::string& origin);

//TS 版との違い: スレッドでの相談 (LLM) は受けないので、相談の案内を書かない
Json sprint_card(const Dialogue& dialogue, const std::string& origin);
std::string phase_notice_text(const Json& projection, const std::string& origin);
std::string result_text(const EventRecord& record);

} // namespace concordia::sprints
