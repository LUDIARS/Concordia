// Domain: service-chain
// Genius の card.search (契約の番号 0x07)。Genius の spec/interface/service-link.md が正。
#pragma once
#include "ana/connect/genius_advice.hpp"
#include "chain/single_call.hpp"

namespace concordia::chain {

inline constexpr const char* kGeniusService = "genius";
inline constexpr SinglePeer kGeniusPeer{.service = kGeniusService, .contract_version = 1, .unauthenticated = 0x0702};

//POST /api/clone/query と同じ本文で探し、同じ形の答えにして返す (点は 0〜1 の小数に戻す)
ana::CardSearch card_search(SingleCaller caller);

} // namespace concordia::chain
