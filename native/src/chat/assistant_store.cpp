// Domain: chat-platforms
#include "chat/assistant_store.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::chat {

namespace {

constexpr std::int64_t kKeepMs = 30LL * 24 * 60 * 60 * 1000;
constexpr std::int64_t kThreadLimit = 100;
constexpr std::int64_t kMessageLimit = 500;
//AI に渡す前の発言の数と長さ (UTF-16)
constexpr std::int64_t kHistoryTurns = 30;
constexpr std::size_t kHistoryLength = 40'000;
constexpr std::size_t kTitleLength = 40;
constexpr const char* kUntitled = "新しい会話";

constexpr const char* kThreads = R"(CREATE TABLE assistant_chat_threads (
	id TEXT PRIMARY KEY, owner TEXT NOT NULL, title TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
	running_request_id TEXT, running_since INTEGER);
CREATE INDEX idx_assistant_chat_threads_owner ON assistant_chat_threads(owner, updated_at))";
constexpr const char* kMessages = R"(CREATE TABLE assistant_chat_messages (
	seq INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT NOT NULL UNIQUE, thread_id TEXT NOT NULL, role TEXT NOT NULL CHECK (role IN ('user', 'assistant', 'notice')),
	text TEXT NOT NULL, operations TEXT NOT NULL DEFAULT '[]', request_id TEXT, forgotten INTEGER NOT NULL DEFAULT 0, created_at INTEGER NOT NULL);
CREATE INDEX idx_assistant_chat_messages_thread ON assistant_chat_messages(thread_id, seq);
CREATE UNIQUE INDEX idx_assistant_chat_messages_request ON assistant_chat_messages(thread_id, request_id) WHERE request_id IS NOT NULL)";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "assistant_chat_threads", kThreads);
	org::ensure_table(db, "assistant_chat_messages", kMessages);
	return db;
}

const char* role_name(Role role) {
	switch (role) {
	case Role::User: return "user";
	case Role::Assistant: return "assistant";
	case Role::Notice: return "notice";
	}
	return "";
}

Json thread_json(const Json& row) {
	return Json{{"id", row.at("id")}, {"title", row.at("title").is_null() ? Json(kUntitled) : row.at("title")}, {"created_at", row.at("created_at")},
		{"updated_at", row.at("updated_at")}, {"busy", !row.at("running_request_id").is_null()}};
}

std::optional<Json> owned(org::Tx& tx, const std::string& owner, const std::string& id) {
	return tx.first("SELECT * FROM assistant_chat_threads WHERE id = ? AND owner = ?", {id, owner});
}

void add_message(org::Tx& tx, const org::Clock& clock, const std::string& thread, Role role, const std::string& text, const std::vector<UsedOperation>& used, const Json& request_id) {
	Json operations = Json::array();
	for (const auto& operation : used) operations.push_back(Json{{"name", operation.name}, {"ok", operation.ok}});
	tx.exec("INSERT INTO assistant_chat_messages (id, thread_id, role, text, operations, request_id, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)",
		{clock.id("acm_"), thread, role_name(role), text, lapilli::json::stringify(operations), request_id, clock.now_ms()});
}

} // namespace

AssistantStore::AssistantStore(lapilli::sqlite::Database db, org::Clock clock)
	: store_(with_schema(std::move(db)), {"created_at", "updated_at", "running_since", "seq", "forgotten"}), clock_(std::move(clock)) {}

Json AssistantStore::create(const std::string& owner) {
	const auto id = clock_.id("acth_");
	const auto now = clock_.now_ms();
	return store_.write([&](org::Tx& tx) {
		tx.exec("INSERT INTO assistant_chat_threads (id, owner, created_at, updated_at) VALUES (?, ?, ?, ?)", {id, owner, now, now});
		return thread_json(*owned(tx, owner, id));
	});
}

std::vector<Json> AssistantStore::threads(const std::string& owner) {
	auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM assistant_chat_threads WHERE owner = ? ORDER BY updated_at DESC, id LIMIT ?", {owner, kThreadLimit});
	});
	for (auto& row : rows) row = thread_json(row);
	return rows;
}

std::optional<Json> AssistantStore::thread(const std::string& owner, const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return owned(tx, owner, id); });
	return row ? std::optional(thread_json(*row)) : std::nullopt;
}

std::vector<Json> AssistantStore::messages(const std::string& id) {
	auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM (SELECT * FROM assistant_chat_messages WHERE thread_id = ? ORDER BY seq DESC LIMIT ?) ORDER BY seq", {id, kMessageLimit});
	});
	for (auto& row : rows) {
		row = Json{{"id", row.at("id")}, {"role", row.at("role")}, {"text", row.at("text")}, {"created_at", row.at("created_at")},
			{"operations", lapilli::json::parse(row.at("operations").get<std::string>())}};
	}
	return rows;
}

bool AssistantStore::remove(const std::string& owner, const std::string& id) {
	return store_.write([&](org::Tx& tx) {
		if (tx.exec("DELETE FROM assistant_chat_threads WHERE id = ? AND owner = ?", {id, owner}) == 0) return false;
		tx.exec("DELETE FROM assistant_chat_messages WHERE thread_id = ?", {id});
		return true;
	});
}

AssistantStore::Begin AssistantStore::begin(const std::string& owner, const std::string& id, const std::string& request_id, const std::string& text, bool has_room) {
	return store_.write([&](org::Tx& tx) {
		const auto row = owned(tx, owner, id);
		if (!row) return Begin::NotFound;
		if (tx.first("SELECT id FROM assistant_chat_messages WHERE thread_id = ? AND request_id = ?", {id, request_id})) return Begin::Duplicate;
		if (!has_room || !row->at("running_request_id").is_null()) return Begin::Busy;
		add_message(tx, clock_, id, Role::User, text, {}, request_id);
		const auto now = clock_.now_ms();
		tx.exec("UPDATE assistant_chat_threads SET title = COALESCE(title, ?), updated_at = ?, running_request_id = ?, running_since = ? WHERE id = ?",
			{shared::clip_text(text, kTitleLength), now, request_id, now, id});
		return Begin::Started;
	});
}

bool AssistantStore::running(const std::string& id, const std::string& request_id) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT id FROM assistant_chat_threads WHERE id = ? AND running_request_id = ?", {id, request_id}).has_value(); });
}

std::vector<ai::Turn> AssistantStore::history(const std::string& id, const std::string& request_id) {
	const auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT role, text FROM assistant_chat_messages WHERE thread_id = ? AND role IN ('user', 'assistant') AND forgotten = 0 "
						"AND seq < (SELECT seq FROM assistant_chat_messages WHERE thread_id = ? AND request_id = ?) ORDER BY seq DESC LIMIT ?",
			{id, id, request_id, kHistoryTurns});
	});
	std::vector<ai::Turn> out;
	std::size_t length = 0;
	for (const auto& row : rows) {
		auto text = row.at("text").get<std::string>();
		length += lapilli::text::js_length(text);
		if (length > kHistoryLength) break;
		out.push_back({row.at("role") == "assistant", std::move(text)});
	}
	//利用者の発言から始める
	while (!out.empty() && out.back().assistant) out.pop_back();
	std::reverse(out.begin(), out.end());
	return out;
}

void AssistantStore::finish(const std::string& id, const std::string& request_id, Role role, const std::string& text, const std::vector<UsedOperation>& used, bool forget) {
	store_.write([&](org::Tx& tx) {
		//消された会話と、もう止まった扱いになった発言には書かない
		if (tx.exec("UPDATE assistant_chat_threads SET running_request_id = NULL, running_since = NULL, updated_at = ? WHERE id = ? AND running_request_id = ?", {clock_.now_ms(), id, request_id}) == 0) return false;
		add_message(tx, clock_, id, role, text, used, nullptr);
		if (forget) tx.exec("UPDATE assistant_chat_messages SET forgotten = 1 WHERE thread_id = ? AND request_id = ?", {id, request_id});
		return true;
	});
}

std::size_t AssistantStore::interrupt(std::optional<std::int64_t> started_before) {
	return store_.write([&](org::Tx& tx) {
		const auto rows = tx.query("SELECT id FROM assistant_chat_threads WHERE running_request_id IS NOT NULL AND running_since < ?", {started_before.value_or(9'007'199'254'740'991)});
		for (const auto& row : rows) {
			const auto id = row.at("id").get<std::string>();
			add_message(tx, clock_, id, Role::Notice, kInterrupted, {}, nullptr);
			tx.exec("UPDATE assistant_chat_threads SET running_request_id = NULL, running_since = NULL WHERE id = ?", {id});
		}
		return rows.size();
	});
}

std::size_t AssistantStore::sweep() {
	return store_.write([&](org::Tx& tx) {
		const auto rows = tx.query("SELECT id FROM assistant_chat_threads WHERE updated_at < ? AND running_request_id IS NULL", {clock_.now_ms() - kKeepMs});
		for (const auto& row : rows) {
			tx.exec("DELETE FROM assistant_chat_messages WHERE thread_id = ?", {row.at("id")});
			tx.exec("DELETE FROM assistant_chat_threads WHERE id = ?", {row.at("id")});
		}
		return rows.size();
	});
}

} // namespace concordia::chat
