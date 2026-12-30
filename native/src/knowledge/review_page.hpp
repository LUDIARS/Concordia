// Domain: knowledge-flow
// 記事レビューの画面 (TS 版 src/knowledge-flow/review-server.ts。計画の決定 71、P9-13)
//   TS 版は別のプロセスが 127.0.0.1:8787 に出していた。C++ 版は Cc の口の中に置き、書く操作には管理トークンを付けて送る
// Thread-safety: 関数だけ
#pragma once
#include "knowledge/store.hpp"

#include <string>

namespace concordia::knowledge {

//記事の一覧 (新しい順) と、送れずに止まった返信。{articles, deliveries}
Json review_list(org::Store& store);
//list は review_list の答え。notice は画面の上に出す知らせ (AI が使えないなど。無ければ空)
std::string review_html(const Json& list, const std::string& notice);
//画面に置く唯一のスクリプトだけを許す Content-Security-Policy
const std::string& review_policy();

} // namespace concordia::knowledge
