// Domain: org-dictionary
// @spec Nexus → Cc の観測とカードの受け口 (v1) / 8. 辞書の更新の提案 `POST /v1/nexus/proposals`
#include "dictionary/memories.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::dictionary {

namespace {

constexpr const char* kDdl = "CREATE TABLE org_shared_memories(memory_key TEXT NOT NULL,revision INTEGER NOT NULL,version TEXT NOT NULL,content TEXT NOT NULL,"
							 "source TEXT NOT NULL,site_id TEXT NOT NULL,actor TEXT NOT NULL,created_at INTEGER NOT NULL,PRIMARY KEY(memory_key, revision))";

std::optional<Json> latest(org::Tx& tx, const std::string& key) {
	return tx.first("SELECT * FROM org_shared_memories WHERE memory_key = ? ORDER BY revision DESC LIMIT 1", {key}, {"revision", "created_at"});
}

} // namespace

void ensure_memories_schema(lapilli::sqlite::Database& db) { org::ensure_table(db, "org_shared_memories", kDdl); }

std::optional<Json> find_memory(org::Store& store, const std::string& key) {
	return store.read([&](org::Tx& tx) { return latest(tx, key); });
}

std::optional<Json> write_memory(org::Store& store, std::int64_t now_ms, const MemoryWrite& change) {
	return store.write([&](org::Tx& tx) -> std::optional<Json> {
		const auto current = latest(tx, change.key);
		if ((current ? org::text_of(*current, "version") : std::nullopt) != change.base_version) return std::nullopt;
		const auto revision = current ? current->at("revision").get<std::int64_t>() + 1 : 1;
		tx.exec("INSERT INTO org_shared_memories(memory_key, revision, version, content, source, site_id, actor, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
			{change.key, revision, lapilli::crypto::sha256_hex(change.content), change.content, change.source, change.site_id, change.actor, now_ms});
		return latest(tx, change.key);
	});
}

std::vector<Json> list_memories(org::Store& store) {
	return store.read([](org::Tx& tx) {
		return tx.query("SELECT m.* FROM org_shared_memories m WHERE m.revision = (SELECT MAX(revision) FROM org_shared_memories WHERE memory_key = m.memory_key) ORDER BY m.memory_key", {},
			{"revision", "created_at"});
	});
}

std::vector<Json> memory_versions(org::Store& store, const std::string& key) {
	return store.read([&](org::Tx& tx) { return tx.query("SELECT * FROM org_shared_memories WHERE memory_key = ? ORDER BY revision DESC LIMIT 50", {key}, {"revision", "created_at"}); });
}

bool remove_memory(org::Store& store, const std::string& key) {
	return store.write([&](org::Tx& tx) { return tx.exec("DELETE FROM org_shared_memories WHERE memory_key = ?", {key}) > 0; });
}

} // namespace concordia::dictionary
