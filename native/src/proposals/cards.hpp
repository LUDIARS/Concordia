// Domain: governance
// 確認待ちの提案を管制カードにする (TS 版 src/control-cards/sources.ts と card-sync-policy.ts の、起動の提案の分)。
#pragma once
#include "control_cards/repository.hpp"
#include "proposals/store.hpp"

namespace concordia::proposals {

//pending の行をカードにし、pending を抜けた行のカードを閉じる。kaizen-proposal は提案の行を持つカードだけを閉じる
//(行の無い昔のカードは人が「済み」にする)。link は /control の URL
void sync_cards(control_cards::ControlCardRepository& cards, org::Store& store, const std::function<std::string()>& new_id, std::int64_t now, const std::string& link);

//提案の種類 → 管制カードの出所の種類 (知らない種類は空)
std::string card_source(const std::string& kind);

} // namespace concordia::proposals
