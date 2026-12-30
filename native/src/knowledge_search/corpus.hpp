// Domain: knowledge-search
// 検索する手元の文書の読み出し (TS 版 src/knowledge-search/corpus.ts。計画の決定 71、P9-13)
//   - ナレッジフローの採用文書・Notion 記事マップ・巡回チャットの知識の断片。表はほかの機能の物で、読むだけ。まだ無ければ空として扱う
//   - Notion 記事マップと断片を作る取り込みは、C++ 版にはまだ無い
// Thread-safety: 関数だけ
#pragma once
#include "knowledge_search/okf.hpp"
#include "knowledge_search/rank.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::knowledge_search {

struct CorpusDoc {
	SearchDoc doc;	//tags は okf のタグ (無ければ空)
	std::string source;	//knowledge-flow・notion・ludiars
	std::string body_hash;
	std::optional<OkfTags> okf;	//出典で決まっているタグ。無ければ AI で付ける対象
	void set_okf(std::optional<OkfTags> tags);
};

//ナレッジ検索の対象の全部
std::vector<CorpusDoc> load_corpus(org::Tx& tx);

//範囲を決めた読み出し (議論の返事)。Notion は指定したルートの下だけで、断片の本文を使う
struct CorpusScope {
	std::vector<std::string> notion_root_ids;
	bool knowledge_flow = false;
};
std::vector<CorpusDoc> load_corpus(org::Tx& tx, const CorpusScope& scope);

} // namespace concordia::knowledge_search
