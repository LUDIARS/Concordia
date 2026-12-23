// 手元の知識 (Notion の写しとナレッジフローの採用文書) から質問に合う文書を選ぶ (TS 版 src/team-discussion-conversation/answer-local.ts・
// src/knowledge-search/{corpus,rank}.ts・src/rules/knowledge-select.ts の knowledgeTerms のうち、範囲を決めた検索の分。計画の決定 71、P9-11)。
// 表はほかの機能の物で、読むだけ。まだ無ければ空として扱う。
// Thread-safety: 関数だけ
#pragma once
#include "discussion/answer.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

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
//点の高い順に limit 件、本文の合計 max_bytes まで (1 件目は大きくても入れる)。docs の添字を返す
std::vector<std::size_t> rank_documents(const std::string& query, const std::vector<SearchDoc>& docs, std::size_t limit, std::size_t max_bytes);

std::vector<Material> read_local_material(org::Store& store, const std::string& question, const Sources& sources);

} // namespace concordia::discussion
