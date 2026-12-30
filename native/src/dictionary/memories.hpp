// Domain: org-dictionary
// 組織の辞書のうち、本人が承諾して組織に出したメモリ (計画の決定 71)。Nexus の提案を人が採用したときだけ増える。
//   表 org_shared_memories は C++ 版だけの表。1 行が 1 つの版で、一番新しい版が今の中身。版の名前は中身の SHA-256。
//   本人が取り下げるとき (消す) は、古い版も含めて全部消す。
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

void ensure_memories_schema(lapilli::sqlite::Database& db);

struct MemoryWrite {
	std::string key;
	std::optional<std::string> base_version;	//今の版がこれのときだけ書く。nullopt は「まだ無い」
	std::string content;
	std::string source;	//どの提案からか
	std::string site_id;	//承諾した本人の拠点
	std::string actor;	//採用した人
};
//今の版の行 (memory_key・revision・version・content・source・site_id・actor・created_at)
std::optional<Json> find_memory(org::Store& store, const std::string& key);
//書いたらその行。今の版が base_version と違えば nullopt
std::optional<Json> write_memory(org::Store& store, std::int64_t now_ms, const MemoryWrite& change);
std::vector<Json> list_memories(org::Store& store);	//今の版だけ、名前の順
std::vector<Json> memory_versions(org::Store& store, const std::string& key);	//新しい順に 50 件
bool remove_memory(org::Store& store, const std::string& key);

} // namespace concordia::dictionary
