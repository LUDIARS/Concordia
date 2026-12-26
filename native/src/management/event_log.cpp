// Domain: management
#include "management/event_log.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <regex>

namespace concordia::management {

using lapilli::sqlite::Statement;

namespace {

constexpr const char* kCreate = R"SQL(
CREATE TABLE management_events (
  seq               INTEGER PRIMARY KEY AUTOINCREMENT,
  event_key         TEXT NOT NULL UNIQUE,
  source            TEXT NOT NULL,
  kind              TEXT NOT NULL,
  project_code      TEXT NOT NULL,
  target_key        TEXT,
  origin            TEXT NOT NULL CHECK(origin IN ('human', 'ai', 'system')),
  parent_request_id TEXT,
  summary           TEXT NOT NULL,
  ref_url           TEXT,
  observed_at       INTEGER NOT NULL,
  created_at        INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_management_events_project ON management_events(project_code, seq);
)SQL";

const std::vector<std::string> kColumns = {
	"seq", "event_key", "source", "kind", "project_code", "target_key", "origin", "parent_request_id",
	"summary", "ref_url", "observed_at", "created_at",
};

constexpr const char* kSelect = "SELECT seq, event_key, source, kind, project_code, target_key, origin, parent_request_id, "
	"summary, ref_url, observed_at, created_at FROM management_events ";

ManagementEvent read_event(const Statement& s) {
	ManagementEvent e;
	e.seq = s.column_int64(0);
	e.event_key = s.column_text(1);
	e.source = s.column_text(2);
	e.kind = s.column_text(3);
	e.project_code = s.column_text(4);
	e.target_key = s.column_optional<std::string>(5);
	e.origin = s.column_text(6);
	e.parent_request_id = s.column_optional<std::string>(7);
	e.summary = s.column_text(8);
	e.ref_url = s.column_optional<std::string>(9);
	e.observed_at = s.column_int64(10);
	e.created_at = s.column_int64(11);
	return e;
}

[[noreturn]] void fail(const std::string& message) { throw EventInputError(message); }

bool matches(const std::string& text, const std::regex& re) { return std::regex_match(text, re); }

} // namespace

std::string require_text(std::string_view value, std::string_view field, std::size_t limit) {
	const std::string text = lapilli::text::js_trim(value);
	if (text.empty()) fail(std::string(field) + " は必須です");
	if (lapilli::text::js_length(text) > limit) fail(std::string(field) + " は " + std::to_string(limit) + " 文字以内です");
	return text;
}

std::string require_key(std::string_view value, std::string_view field) {
	static const std::regex re("[A-Za-z0-9][A-Za-z0-9._:/#-]{0,199}");
	std::string text = require_text(value, field, 200);
	if (!matches(text, re)) fail(std::string(field) + " の形式が不正です");
	return text;
}

std::string require_kind(std::string_view value, std::string_view field) {
	static const std::regex re("[a-z][a-z0-9_-]{1,40}");
	std::string text = require_text(value, field, 41);
	if (!matches(text, re)) fail(std::string(field) + " は英小文字・数字・_- で指定します");
	return text;
}

std::string require_project(std::string_view value) {
	static const std::regex re("[A-Za-z0-9][A-Za-z0-9._-]{0,63}");
	std::string text = require_text(value, "project_code", 64);
	if (!matches(text, re)) fail("project_code の形式が不正です");
	return text;
}

EventLog::EventLog(lapilli::sqlite::Database db) : db_(std::move(db)) {
	lapilli::sqlite::Transaction tx(db_);
	auto columns = db_.table_columns("management_events");
	if (columns.empty()) {
		db_.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kColumns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw EventLogSchemaError("management_events lacks columns: " + missing);
	}
	tx.commit();
}

std::optional<ManagementEvent> EventLog::find_by_key(const std::string& key) const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string(kSelect) + "WHERE event_key = ?");
	stmt.bind_all(key);
	return stmt.first(read_event);
}

std::optional<ManagementEvent> EventLog::latest_of_kind(const std::string& project, const std::string& source, const std::string& kind) const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string(kSelect) + "WHERE project_code = ? AND source = ? AND kind = ? ORDER BY seq DESC LIMIT 1");
	stmt.bind_all(project, source, kind);
	return stmt.first(read_event);
}

std::vector<ManagementEvent> EventLog::after(std::int64_t after_seq, int limit) const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string(kSelect) + "WHERE seq > ? ORDER BY seq ASC LIMIT ?");
	stmt.bind_all(after_seq, static_cast<std::int64_t>(limit));
	std::vector<ManagementEvent> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_event(s)); });
	return out;
}

std::int64_t EventLog::max_seq() const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT COALESCE(MAX(seq), 0) FROM management_events");
	return stmt.first([](const Statement& s) { return s.column_int64(0); }).value_or(0);
}

std::optional<ManagementEvent> EventLog::record_internal(const InternalEventInput& input, std::int64_t now) {
	ManagementEvent event;
	event.kind = require_kind(input.kind);
	event.event_key = require_key(input.event_key, "event_key");
	event.source = "cc";
	event.project_code = require_project(input.project_code);
	if (input.target_key) event.target_key = require_key(*input.target_key, "target_key");
	if (input.origin != "ai" && input.origin != "system") fail("origin は ai か system です");
	event.origin = input.origin;
	event.summary = require_text(input.summary, "summary", kSummaryLimit);
	event.ref_url = input.ref_url;
	event.observed_at = now;
	event.created_at = now;

	std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto exists = db_.prepare("SELECT 1 FROM management_events WHERE event_key = ?");
	exists.bind_all(event.event_key);
	if (exists.first([](const Statement&) { return true; })) return std::nullopt;
	auto insert = db_.prepare("INSERT INTO management_events (event_key, source, kind, project_code, target_key, origin, "
		"parent_request_id, summary, ref_url, observed_at, created_at) VALUES (?, ?, ?, ?, ?, ?, NULL, ?, ?, ?, ?)");
	insert.bind_all(event.event_key, event.source, event.kind, event.project_code, event.target_key, event.origin,
		event.summary, event.ref_url, event.observed_at, event.created_at);
	event.seq = insert.run().last_insert_rowid;
	tx.commit();
	return event;
}

} // namespace concordia::management
