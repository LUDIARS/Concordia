// Domain: team-discussion-conversation
// 手元の知識 (Notion の写しとナレッジフローの採用文書) から質問に合う文書を選ぶ (TS 版 src/team-discussion-conversation/answer-local.ts。
// 計画の決定 71、P9-11)。文書の読み出しと順位付けは knowledge_search と同じ物を使う。
// Thread-safety: 関数だけ
#pragma once
#include "discussion/answer.hpp"
#include "knowledge_search/rank.hpp"
#include "org/store.hpp"

#include <string>
#include <vector>

namespace concordia::discussion {

using knowledge_search::SearchDoc;
using knowledge_search::rank_documents;

std::vector<Material> read_local_material(org::Store& store, const std::string& question, const Sources& sources);

} // namespace concordia::discussion
