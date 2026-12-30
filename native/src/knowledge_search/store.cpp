// Domain: knowledge-search
#include "knowledge_search/store.hpp"

#include <utility>

namespace concordia::knowledge_search {

namespace {

constexpr std::int64_t kMaxAttempts = 3;

void write_tags(org::Tx& tx, const CorpusDoc& doc, const Json& okf, std::int64_t attempts, std::int64_t now_sec) {
	tx.exec("INSERT INTO knowledge_search_tags (doc_key, body_hash, okf, attempts, updated_at) VALUES (?, ?, ?, ?, ?) "
			"ON CONFLICT(doc_key) DO UPDATE SET body_hash = excluded.body_hash, okf = excluded.okf, attempts = excluded.attempts, updated_at = excluded.updated_at",
		{doc.doc.key, doc.body_hash, okf, attempts, now_sec});
}

Json doc_json(const CorpusDoc& doc) {
	return Json{{"key", doc.doc.key}, {"title", doc.doc.title}, {"url", org::or_null(doc.doc.url)}, {"body", doc.doc.body}, {"tags", doc.doc.tags}, {"source", doc.source}, {"hash", doc.body_hash},
		{"okf", doc.okf ? Json(lapilli::json::stringify(okf_json(*doc.okf))) : Json(nullptr)}};
}
CorpusDoc doc_of(const Json& row) {
	const auto text = [&](const char* key) { return org::text_of(row, key).value_or(""); };
	const auto okf = org::text_of(row, "okf");
	return CorpusDoc{{text("key"), text("title"), org::text_of(row, "url"), text("body"), row.at("tags").get<std::vector<std::string>>()}, text("source"), text("hash"), okf ? read_okf(*okf) : std::nullopt};
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "knowledge_search_requests",
		"CREATE TABLE IF NOT EXISTS knowledge_search_requests (id INTEGER PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, channel TEXT NOT NULL, thread_ts TEXT, "
		"user_id TEXT, query TEXT NOT NULL, state TEXT NOT NULL, hits INTEGER NOT NULL DEFAULT 0, error TEXT, trial_context TEXT, received_at INTEGER NOT NULL, finished_at INTEGER)");
	org::ensure_table(db, "knowledge_search_tags",
		"CREATE TABLE IF NOT EXISTS knowledge_search_tags (doc_key TEXT PRIMARY KEY, body_hash TEXT NOT NULL, okf TEXT, attempts INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL)");
	org::ensure_table(db, "knowledge_search_waiting", "CREATE TABLE IF NOT EXISTS knowledge_search_waiting (request_id INTEGER PRIMARY KEY, ranked TEXT NOT NULL, reply_to TEXT NOT NULL)");
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> columns = {"id", "request_id", "hits", "received_at", "finished_at", "attempts", "updated_at"};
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

void keep_waiting(org::Store& store, const WaitingSearch& search) {
	Json ranked = Json::array();
	for (const auto& doc : search.ranked) ranked.push_back(doc_json(doc));
	store.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO knowledge_search_waiting (request_id, ranked, reply_to) VALUES (?, ?, ?) ON CONFLICT DO NOTHING", {search.id, lapilli::json::stringify(ranked), lapilli::json::stringify(search.where)});
	});
}

void forget_waiting(org::Store& store, std::int64_t id) {
	store.write([&](org::Tx& tx) { return tx.exec("DELETE FROM knowledge_search_waiting WHERE request_id = ?", {id}); });
}

std::vector<WaitingSearch> waiting_searches(org::Store& store) {
	std::vector<WaitingSearch> out;
	for (const auto& row : store.read([](org::Tx& tx) {
			 return tx.query("SELECT w.request_id, w.ranked, w.reply_to, r.query, r.received_at FROM knowledge_search_waiting w JOIN knowledge_search_requests r ON r.id = w.request_id WHERE r.state = 'received' ORDER BY w.request_id");
		 })) {
		WaitingSearch search{row.at("request_id").get<std::int64_t>(), org::text_of(row, "query").value_or(""), {}, lapilli::json::parse(org::text_of(row, "reply_to").value_or("null")), row.at("received_at").get<std::int64_t>()};
		for (const auto& doc : lapilli::json::parse(org::text_of(row, "ranked").value_or("[]"))) search.ranked.push_back(doc_of(doc));
		out.push_back(std::move(search));
	}
	return out;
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
