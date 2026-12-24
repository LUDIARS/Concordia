// Domain: knowledge-search
#include "knowledge_search/store.hpp"

namespace concordia::knowledge_search {

namespace {

constexpr std::int64_t kMaxAttempts = 3;

void write_tags(org::Tx& tx, const CorpusDoc& doc, const Json& okf, std::int64_t attempts, std::int64_t now_sec) {
	tx.exec("INSERT INTO knowledge_search_tags (doc_key, body_hash, okf, attempts, updated_at) VALUES (?, ?, ?, ?, ?) "
			"ON CONFLICT(doc_key) DO UPDATE SET body_hash = excluded.body_hash, okf = excluded.okf, attempts = excluded.attempts, updated_at = excluded.updated_at",
		{doc.doc.key, doc.body_hash, okf, attempts, now_sec});
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "knowledge_search_requests",
		"CREATE TABLE IF NOT EXISTS knowledge_search_requests (id INTEGER PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, channel TEXT NOT NULL, thread_ts TEXT, "
		"user_id TEXT, query TEXT NOT NULL, state TEXT NOT NULL, hits INTEGER NOT NULL DEFAULT 0, error TEXT, trial_context TEXT, received_at INTEGER NOT NULL, finished_at INTEGER)");
	org::ensure_table(db, "knowledge_search_tags",
		"CREATE TABLE IF NOT EXISTS knowledge_search_tags (doc_key TEXT PRIMARY KEY, body_hash TEXT NOT NULL, okf TEXT, attempts INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL)");
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> columns = {"id", "hits", "received_at", "finished_at", "attempts", "updated_at"};
	return columns;
}

std::optional<std::int64_t> claim_request(org::Store& store, const NewRequest& request, std::int64_t now_sec) {
	return store.write([&](org::Tx& tx) -> std::optional<std::int64_t> {
		const auto added = tx.exec("INSERT INTO knowledge_search_requests (request_key, channel, thread_ts, user_id, query, state, received_at) VALUES (?, ?, ?, ?, ?, 'received', ?) ON CONFLICT DO NOTHING",
			{request.key, request.channel, org::or_null(request.thread), org::or_null(request.user_id), request.query, now_sec});
		if (added != 1) return std::nullopt;
		return tx.first("SELECT id FROM knowledge_search_requests WHERE request_key = ?", {request.key})->at("id").get<std::int64_t>();
	});
}

void finish_request(org::Store& store, std::int64_t id, const std::string& state, std::size_t hits, const std::optional<std::string>& error, std::int64_t now_sec) {
	store.write([&](org::Tx& tx) {
		return tx.exec("UPDATE knowledge_search_requests SET state = ?, hits = ?, error = ?, finished_at = ? WHERE id = ? AND state = 'received'",
			{state, static_cast<std::int64_t>(hits), org::or_null(error), now_sec, id});
	});
}

void save_trial_context(org::Store& store, std::int64_t id, const std::string& context) {
	store.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_search_requests SET trial_context = ? WHERE id = ?", {context, id}); });
}

std::optional<std::string> trial_context_of(org::Store& store, std::int64_t id) {
	const auto row = store.read([&](org::Tx& tx) { return tx.first("SELECT trial_context FROM knowledge_search_requests WHERE id = ? AND state = 'answered'", {id}); });
	auto context = row ? org::text_of(*row, "trial_context") : std::nullopt;
	return context && !context->empty() ? context : std::nullopt;
}

std::optional<TagRecord> find_tags(org::Tx& tx, const std::string& key) {
	const auto row = tx.first("SELECT body_hash, okf, attempts FROM knowledge_search_tags WHERE doc_key = ?", {key});
	if (!row) return std::nullopt;
	const auto okf = org::text_of(*row, "okf");
	return TagRecord{org::text_of(*row, "body_hash").value_or(""), okf ? read_okf(*okf) : std::nullopt, row->at("attempts").get<std::int64_t>()};
}

void put_tags(org::Store& store, const CorpusDoc& doc, const OkfTags& okf, std::int64_t now_sec) {
	store.write([&](org::Tx& tx) {
		write_tags(tx, doc, lapilli::json::stringify(okf_json(okf)), 0, now_sec);
		return true;
	});
}

void fail_tags(org::Store& store, const CorpusDoc& doc, std::int64_t now_sec) {
	store.write([&](org::Tx& tx) {
		const auto before = find_tags(tx, doc.doc.key);
		write_tags(tx, doc, nullptr, before && before->body_hash == doc.body_hash ? before->attempts + 1 : 1, now_sec);
		return true;
	});
}

std::vector<CorpusDoc> tagged_corpus(org::Store& store) {
	return store.read([](org::Tx& tx) {
		auto docs = load_corpus(tx);
		for (auto& doc : docs) {
			if (doc.okf) continue;
			if (auto record = find_tags(tx, doc.doc.key); record && record->body_hash == doc.body_hash) doc.set_okf(std::move(record->okf));
		}
		return docs;
	});
}

std::vector<CorpusDoc> untagged_documents(org::Store& store, std::size_t limit) {
	return store.read([&](org::Tx& tx) {
		std::vector<CorpusDoc> out;
		for (auto& doc : load_corpus(tx)) {
			if (out.size() >= limit) break;
			if (doc.okf) continue;
			const auto record = find_tags(tx, doc.doc.key);
			if (!record || record->body_hash != doc.body_hash || (!record->okf && record->attempts < kMaxAttempts)) out.push_back(std::move(doc));
		}
		return out;
	});
}

} // namespace concordia::knowledge_search
