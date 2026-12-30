// Domain: team-discussion-conversation
// Notion を環境のワーカーに読ませるときの、頼みと答えの形 (spec/feature/delegated-thinking.md の「環境の PC で読む物」)。
// 管制は連携トークンを持たず、どのページが要るかだけを書く。読む順・上限・トークンは、読む側 (notion.hpp) が決める。
// Thread-safety: 関数だけ
#pragma once
#include "discussion/answer.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

inline constexpr const char* kReadMaterial = "notion-material";	//議論の返事の資料
inline constexpr const char* kReadPage = "notion-page";	//1 ページ (ナレッジフローの記事)

//{summaryPageId, rootPageIds, question} → {pages: [{pageId, title, text, url}]}
Json material_params(const Sources& sources, const std::string& question);
//{pageId} → {pages: [1 つ]}
Json page_params(const std::string& page_id);
Json pages_json(const std::vector<Material>& pages);
std::optional<std::vector<Material>> parse_pages(const Json& value);	//形が違えば nullopt

} // namespace concordia::discussion
