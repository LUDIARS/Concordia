// Domain: knowledge-search
// ナレッジ検索の台帳とタグの保存 (TS 版 src/knowledge-search/{request-store,tag-store}.ts。計画の決定 71、P9-13)。表は TS 版と同じ形。時刻は秒。
// Thread-safety: thread-safe (org::Store の鍵で守る)
#pragma once
#include "knowledge_search/corpus.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::knowledge_search {

void ensure_schema(lapilli::sqlite::Database& db);
const std::vector<std::string>& integer_columns();

struct NewRequest {
	std::string key;	//同じ投稿・同じワークフローの実行は 1 回だけ受ける
	std::string channel;
	std::optional<std::string> thread;
	std::optional<std::string> user_id;
	std::string query;
};
//新しく受けたらその番号。受け付け済みなら nullopt
std::optional<std::int64_t> claim_request(org::Store& store, const NewRequest& request, std::int64_t now_sec);
//state は answered・no_hits・failed・usage。received のときだけ変わる
void finish_request(org::Store& store, std::int64_t id, const std::string& state, std::size_t hits, const std::optional<std::string>& error, std::int64_t now_sec);
void save_trial_context(org::Store& store, std::int64_t id, const std::string& context);
//回答済みの要求の資料
std::optional<std::string> trial_context_of(org::Store& store, std::int64_t id);

//委託したまとめの答えを待っている検索。管制が上げ直しても、続きを返せるように残す
struct WaitingSearch {
	std::int64_t id = 0;
	std::string query;
	std::vector<CorpusDoc> ranked;	//頼んだときの資料。答えの出典の番号は、この並びを指す
	Json where;	//返信先 (slack.hpp が読む)
	std::int64_t received_at = 0;
};
void keep_waiting(org::Store& store, const WaitingSearch& search);
void forget_waiting(org::Store& store, std::int64_t id);
//まだ終わっていない物。受け付けた順
std::vector<WaitingSearch> waiting_searches(org::Store& store);

struct TagRecord {
	std::string body_hash;
	std::optional<OkfTags> okf;
	std::int64_t attempts = 0;
};
std::optional<TagRecord> find_tags(org::Tx& tx, const std::string& key);
void put_tags(org::Store& store, const CorpusDoc& doc, const OkfTags& okf, std::int64_t now_sec);
//同じ本文なら回数を足す
void fail_tags(org::Store& store, const CorpusDoc& doc, std::int64_t now_sec);

//全部の文書に、保存したタグを結ぶ (本文が変わっていれば結ばない)
std::vector<CorpusDoc> tagged_corpus(org::Store& store);
//タグを付ける文書を limit 件まで。本文が同じまま 3 回失敗した物は除く
std::vector<CorpusDoc> untagged_documents(org::Store& store, std::size_t limit);

} // namespace concordia::knowledge_search
