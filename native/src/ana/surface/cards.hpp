// Domain: ana-engine
// 台帳から管制カードの元を作る。出所は 2 つ:
//   ana-decision   開いている判断。鍵は判断の ID で、版が変わっても 1 枚のまま
//   ana-attention  人の対応が要る run (停止・再認証・公開待ち・滞留)。鍵は run の ID
// カードと通知では答えられない (U12)。載せるのは説明と、画面の判断へのリンクだけ。入力の値・ID・提供者の文は載せない。
#pragma once
#include "ana/ledger/store.hpp"
#include "ana/services/registry.hpp"
#include "control_cards/card.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace concordia::ana::surface {

inline constexpr const char* kDecisionCards = "ana-decision";
inline constexpr const char* kAttentionCards = "ana-attention";

struct CardInput {
	std::function<std::shared_ptr<const Action>(const Pin&)> action;
	std::string web_base;
	std::int64_t now = 0;
};
//2 つの出所の分を合わせて返す
std::vector<control_cards::CardSourceItem> card_items(LedgerTx& tx, const CardInput& input);

} // namespace concordia::ana::surface
