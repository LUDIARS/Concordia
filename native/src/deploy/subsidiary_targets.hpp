// Domain: service-deployed-notify
// 子会社の通知先の候補を組織の登録簿から作る (TS 版 src/deploy/subsidiary-notification-candidates.ts。計画の決定 60、P9)。
#pragma once
#include "deploy/notices.hpp"
#include "org/registry.hpp"

namespace concordia::deploy {

//有効な宛先だけ。include_intake なら、受付のチャンネルを持つ子会社にそのチャンネルも足す
std::vector<SubsidiaryCandidate> subsidiary_candidates(org::Store& store, bool include_intake);

} // namespace concordia::deploy
