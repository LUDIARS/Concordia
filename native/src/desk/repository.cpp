// Domain: request-desk
#include "desk/repository.hpp"

#include <algorithm>

namespace concordia::desk {

using lapilli::sqlite::Statement;

namespace {

//TS 版 v5-desk-cards-migration.ts (156)
constexpr const char* kCreate156 = R"SQL(
CREATE TABLE desk_requests (
  id                 TEXT PRIMARY KEY,
  request_key        TEXT NOT NULL UNIQUE,
  origin             TEXT NOT NULL CHECK (origin IN ('web', 'discord')),
  requester          TEXT NOT NULL,
  provider           TEXT NOT NULL CHECK (provider IN ('claude', 'codex')),
  body               TEXT NOT NULL,
  state              TEXT NOT NULL CHECK (state IN ('accepted', 'launching', 'launch_unknown', 'running', 'finished', 'launch_failed')),
  spawn_id           TEXT UNIQUE,
  session_id         TEXT,
  launch_deadline_at INTEGER,
  error              TEXT,
  discord_thread_id  TEXT,
  created_at         INTEGER NOT NULL,
  updated_at         INTEGER NOT NULL,
  revision           INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX desk_requests_state ON desk_requests(state, created_at);
CREATE INDEX desk_requests_session ON desk_requests(session_id);
)SQL";

//TS 版 desk-actio-routing-migration.ts (162)
constexpr const char* kAlter162 = R"SQL(
ALTER TABLE desk_requests ADD COLUMN routing_enabled INTEGER NOT NULL DEFAULT 0;
ALTER TABLE desk_requests ADD COLUMN requested_project TEXT;
ALTER TABLE desk_requests ADD COLUMN project_code TEXT;
ALTER TABLE desk_requests ADD COLUMN routing_repo TEXT;
ALTER TABLE desk_requests ADD COLUMN task_reference TEXT;
ALTER TABLE desk_requests ADD COLUMN previous_session_id TEXT;
ALTER TABLE desk_requests ADD COLUMN delivery TEXT;
ALTER TABLE desk_requests ADD COLUMN delivery_at INTEGER;
ALTER TABLE desk_requests ADD COLUMN routing_issue TEXT;
ALTER TABLE desk_requests ADD COLUMN retry_at INTEGER NOT NULL DEFAULT 0;
CREATE INDEX desk_requests_routing ON desk_requests(routing_enabled, retry_at, created_at);
)SQL";

const std::vector<std::string> kRequired = {
	"id", "request_key", "origin", "requester", "provider", "body", "state", "spawn_id", "session_id", "launch_deadline_at", "error",
	"discord_thread_id", "created_at", "updated_at", "revision", "routing_enabled", "requested_project", "project_code", "routing_repo",
	"task_reference", "previous_session_id", "delivery", "delivery_at", "routing_issue", "retry_at",
};

constexpr const char* kColumns =
	"id, request_key, origin, requester, provider, body, state, spawn_id, session_id, launch_deadline_at, error, discord_thread_id, "
	"created_at, updated_at, revision, routing_enabled, requested_project, project_code, routing_repo, task_reference, previous_session_id, "
	"delivery, delivery_at, routing_issue, retry_at, requester_trusted";

DeskRequest read_request(const Statement& s) {
	DeskRequest r;
	r.id = s.column_text(0);
	r.request_key = s.column_text(1);
	r.origin = s.column_text(2);
	r.requester = s.column_text(3);
	r.provider = s.column_text(4);
	r.body = s.column_text(5);
	r.state = parse_desk_state(s.column_text(6)).value_or(DeskState::accepted);
	r.spawn_id = s.column_optional<std::string>(7);
	r.session_id = s.column_optional<std::string>(8);
	r.launch_deadline_at = s.column_optional<std::int64_t>(9);
	r.error = s.column_optional<std::string>(10);
	r.discord_thread_id = s.column_optional<std::string>(11);
	r.created_at = s.column_int64(12);
	r.updated_at = s.column_int64(13);
	r.revision = s.column_int64(14);
	r.routing_enabled = s.column_int64(15);
	r.requested_project = s.column_optional<std::string>(16);
	r.project_code = s.column_optional<std::string>(17);
	r.routing_repo = s.column_optional<std::string>(18);
	r.task_reference = s.column_optional<std::string>(19);
	r.previous_session_id = s.column_optional<std::string>(20);
	r.delivery = s.column_optional<std::string>(21);
	r.delivery_at = s.column_optional<std::int64_t>(22);
	r.routing_issue = s.column_optional<std::string>(23);
	r.retry_at = s.column_int64(24);
	r.requester_trusted = s.column_int64(25) != 0;
	return r;
}

std::string select(std::string_view where) {
	return std::string("SELECT ") + kColumns + " FROM desk_requests " + std::string(where);
}

} // namespace

void ensure_desk_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	auto columns = db.table_columns("desk_requests");
	if (columns.empty()) {
		db.exec(kCreate156);
		db.exec(kAlter162);
		db.exec("ALTER TABLE desk_requests ADD COLUMN requester_trusted INTEGER NOT NULL DEFAULT 0");
	} else {
		std::string missing;
		for (const auto& name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		//古い形の表を勝手に作り直さない (TS 版の移行 156・162 を先に当てる)
		if (!missing.empty()) throw DeskSchemaError("desk_requests lacks columns: " + missing + " (apply the TS migrations up to 162 first)");
		if (std::find(columns.begin(), columns.end(), "requester_trusted") == columns.end()) {
			db.exec("ALTER TABLE desk_requests ADD COLUMN requester_trusted INTEGER NOT NULL DEFAULT 0");
		}
	}
	tx.commit();
}

DeskRepository::DeskRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::optional<DeskRequest> DeskRepository::find_locked(const std::string& id) {
	auto stmt = db_.prepare(select("WHERE id = ?"));
	stmt.bind_all(id);
	return stmt.first(read_request);
}

std::optional<DeskRequest> DeskRepository::find(const std::string& id) {
	const std::lock_guard lock(mutex_);
	return find_locked(id);
}

std::optional<DeskRequest> DeskRepository::find_by_key(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select("WHERE request_key = ?"));
	stmt.bind_all(key);
	return stmt.first(read_request);
}

std::vector<DeskRequest> DeskRepository::list(std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select("ORDER BY created_at DESC, id DESC LIMIT ?"));
	stmt.bind_all(limit);
	std::vector<DeskRequest> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_request(s)); });
	return out;
}

std::optional<DeskRequest> DeskRepository::due_for_routing(std::int64_t now) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select(
		"WHERE routing_enabled = 1 "
		"AND (routing_issue IS NULL OR (routing_issue = 'delivery' AND delivery IN ('sending', 'sent', 'claimed'))) "
		"AND state IN ('accepted', 'launching', 'launch_unknown', 'running') AND retry_at <= ? "
		"ORDER BY retry_at, created_at, id LIMIT 1"));
	stmt.bind_all(now);
	return stmt.first(read_request);
}

std::vector<DeskRequest> DeskRepository::routing_issues() {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select("WHERE routing_issue IS NOT NULL ORDER BY created_at"));
	std::vector<DeskRequest> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_request(s)); });
	return out;
}

DeskRequest DeskRepository::insert(const NewDeskRequest& input, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare(
		"INSERT INTO desk_requests (id, request_key, origin, requester, provider, body, state, created_at, updated_at, revision, routing_enabled, "
		"requested_project, requester_trusted) VALUES (?, ?, ?, ?, ?, ?, 'accepted', ?, ?, 1, ?, ?, ?)");
	stmt.bind_all(input.id, input.request_key, input.origin, input.requester, input.provider, input.body, now, now, input.routing_enabled,
		input.requested_project, std::int64_t{input.requester_trusted ? 1 : 0});
	stmt.run();
	auto row = find_locked(input.id);
	tx.commit();
	if (!row) throw std::logic_error("desk request vanished after insert");
	return *row;
}

std::optional<DeskRequest> DeskRepository::transition(const DeskRequest& current, const DeskRequestPatch& patch, std::int64_t now) {
	if (patch.state && *patch.state != current.state && !can_transition(current.state, *patch.state)) return std::nullopt;
	const auto next = apply_patch(current, patch);
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare(
		"UPDATE desk_requests SET state = ?, spawn_id = ?, session_id = ?, launch_deadline_at = ?, error = ?, updated_at = ?, "
		"revision = revision + 1, project_code = ?, routing_repo = ?, task_reference = ?, previous_session_id = ?, delivery = ?, "
		"delivery_at = ?, routing_issue = ?, retry_at = ? WHERE id = ? AND revision = ?");
	stmt.bind_all(std::string(desk_state_name(next.state)), next.spawn_id, next.session_id, next.launch_deadline_at, next.error, now,
		next.project_code, next.routing_repo, next.task_reference, next.previous_session_id, next.delivery, next.delivery_at, next.routing_issue,
		next.retry_at, current.id, current.revision);
	if (stmt.run().changes != 1) return std::nullopt;
	auto row = find_locked(current.id);
	tx.commit();
	return row;
}

bool DeskRepository::attach_thread(const std::string& id, const std::string& thread_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE desk_requests SET discord_thread_id = ? WHERE id = ? AND (discord_thread_id IS NULL OR discord_thread_id = ?)");
	stmt.bind_all(thread_id, id, thread_id);
	return stmt.run().changes == 1;
}

} // namespace concordia::desk
