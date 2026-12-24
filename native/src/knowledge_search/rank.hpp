// Domain: knowledge-search
// 手元の文書の決まった順位付け (TS 版 src/knowledge-search/rank.ts・okf.ts の normalizeTag・src/rules/knowledge-select.ts の knowledgeTerms。
// 計画の決定 71、P9-13)。ナレッジ検索と、チームの議論の返事 (discussion/local_search・notion) が使う。
//   - 主はタグの一致 (珍しさの 3 倍)、従は題と本文の語の一致 (題は 2 倍)。弱い一致は採らず、同点は鍵の順
// Thread-safety: 関数だけ
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace concordia::knowledge_search {

//英数字の語は w:、それ以外は 2 文字ずつの組を b: で並べる (初めて出た順)
std::vector<std::string> knowledge_terms(const std::string& text);
//検索のタグ (NFKC・小文字・空白は -)。空なら nullopt
std::optional<std::string> normalize_tag(const std::string& raw);

struct SearchDoc {
	std::string key;
	std::string title;
	std::optional<std::string> url;
	std::string body;
	std::vector<std::string> tags;
};

//ナレッジ検索の回答に渡す上限
inline constexpr std::size_t kRankLimit = 8;
inline constexpr std::size_t kRankMaxBytes = 24'000;
//点の高い順に limit 件、本文の合計 max_bytes まで (1 件目は大きくても入れる)。docs の添字を返す
std::vector<std::size_t> rank_documents(const std::string& query, const std::vector<SearchDoc>& docs, std::size_t limit = kRankLimit, std::size_t max_bytes = kRankMaxBytes);

} // namespace concordia::knowledge_search
