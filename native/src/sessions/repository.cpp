#include "sessions/repository.hpp"

#include <lapilli/json.hpp>

#include <algorithm>

namespace concordia::sessions {

using lapilli::sqlite::Statement;

namespace {

//TS 版 schema.ts の sessions (STATEMENTS) + 後付け列 (target_project・active_repos・team_id・
//department_id・escalation_mode) の最終形
constexpr const char* kCreateSessions = R"SQL(
CREATE TABLE sessions (
  id              TEXT PRIMARY KEY,
  provider        TEXT NOT NULL,
  repo_path       TEXT NOT NULL,
  repo_origin     TEXT,
  branch          TEXT,
  host            TEXT NOT NULL,
  started_at      INTEGER NOT NULL,
  ended_at        INTEGER,
  status          TEXT NOT NULL,
  last_seen_at    INTEGER NOT NULL,
  current_task    TEXT,
  transcript_path TEXT,
  metadata        TEXT,
  ws_clients      INTEGER NOT NULL DEFAULT 0,
  target_project  TEXT,
  active_repos    TEXT NOT NULL DEFAULT '[]',
  team_id         TEXT,
  department_id   TEXT,
  escalation_mode INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_sessions_repo_path_active ON sessions(repo_path, status);
CREATE INDEX idx_sessions_repo_origin      ON sessions(repo_origin, status);
CREATE INDEX idx_sessions_status           ON sessions(status, last_seen_at);
CREATE INDEX idx_sessions_host             ON sessions(host, status);
)SQL";

constexpr const char* kCreateEvents = R"SQL(
CREATE TABLE session_events (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  session_id  TEXT NOT NULL,
  ts          INTEGER NOT NULL,
  kind        TEXT NOT NULL,
  payload     TEXT NOT NULL
);
CREATE INDEX idx_events_session ON session_events(session_id, ts);
CREATE INDEX idx_events_kind    ON session_events(kind, ts);
)SQL";

constexpr const char* kCreateTranscripts = R"SQL(
CREATE TABLE transcript_logs (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  session_id  TEXT NOT NULL,
  seq         INTEGER NOT NULL,
  ts          INTEGER NOT NULL,
  kind        TEXT NOT NULL,
  payload     TEXT NOT NULL,
  UNIQUE(session_id, seq)
);
CREATE INDEX idx_transcript_logs_session_ts ON transcript_logs(session_id, ts);
)SQL";

constexpr const char* kCreateStats = R"SQL(
CREATE TABLE session_stats (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  session_id  TEXT NOT NULL,
  ts          INTEGER NOT NULL,
  payload     TEXT NOT NULL
);
CREATE INDEX idx_session_stats_session_ts ON session_stats(session_id, ts DESC);
CREATE INDEX idx_session_stats_ts ON session_stats(ts DESC);
)SQL";

//sessions の後付け列。既存の表に無ければ足す (TS 版の移行と同じ DDL)
const std::vector<std::pair<std::string, std::string>> kSessionLaterColumns = {
	{"ws_clients", "ALTER TABLE sessions ADD COLUMN ws_clients INTEGER NOT NULL DEFAULT 0"},
	{"target_project", "ALTER TABLE sessions ADD COLUMN target_project TEXT"},
	{"active_repos", "ALTER TABLE sessions ADD COLUMN active_repos TEXT NOT NULL DEFAULT '[]'"},
	{"team_id", "ALTER TABLE sessions ADD COLUMN team_id TEXT"},
	{"department_id", "ALTER TABLE sessions ADD COLUMN department_id TEXT"},
	{"escalation_mode", "ALTER TABLE sessions ADD COLUMN escalation_mode INTEGER NOT NULL DEFAULT 0"},
};

void ensure_table(lapilli::sqlite::Database& db, const std::string& table, const char* create,
	const std::vector<std::string>& required) {
	const auto columns = db.table_columns(table);
	if (columns.empty()) {
		db.exec(create);
		return;
	}
	std::string missing;
	for (const auto& name : required) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) {
			missing += (missing.empty() ? "" : ", ") + name;
		}
	}
	if (!missing.empty()) throw SessionSchemaError(table + " lacks columns: " + missing);
}

constexpr const char* kColumns =
	"id, provider, repo_path, repo_origin, branch, host, started_at, ended_at, status, last_seen_at, current_task, "
	"transcript_path, metadata, ws_clients, target_project, active_repos, team_id, department_id, escalation_mode";

SessionRow read_session(const Statement& s) {
	SessionRow r;
	r.id = s.column_text(0);
	r.provider = s.column_text(1);
	r.repo_path = s.column_text(2);
	r.repo_origin = s.column_optional<std::string>(3);
	r.branch = s.column_optional<std::string>(4);
	r.host = s.column_text(5);
	r.started_at = s.column_int64(6);
	r.ended_at = s.column_optional<std::int64_t>(7);
	r.status = s.column_text(8);
	r.last_seen_at = s.column_int64(9);
	r.current_task = s.column_optional<std::string>(10);
	r.transcript_path = s.column_optional<std::string>(11);
	r.metadata = s.column_optional<std::string>(12);
	r.ws_clients = s.column_int64(13);
	r.target_project = s.column_optional<std::string>(14);
	r.active_repos = s.column_text(15);
	r.team_id = s.column_optional<std::string>(16);
	r.department_id = s.column_optional<std::string>(17);
	r.escalation_mode = s.column_int64(18);
	return r;
}

std::string select_where(std::string_view where) {
	return std::string("SELECT ") + kColumns + " FROM sessions " + std::string(where);
}

} // namespace

void ensure_session_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	const auto session_columns = db.table_columns("sessions");
	if (session_columns.empty()) {
		db.exec(kCreateSessions);
	} else {
		ensure_table(db, "sessions", kCreateSessions,
			{"id", "provider", "repo_path", "repo_origin", "branch", "host", "started_at", "ended_at", "status",
				"last_seen_at", "current_task", "transcript_path", "metadata"});
		for (const auto& [name, ddl] : kSessionLaterColumns) {
			if (std::find(session_columns.begin(), session_columns.end(), name) == session_columns.end()) db.exec(ddl);
		}
	}
	ensure_table(db, "session_events", kCreateEvents, {"id", "session_id", "ts", "kind", "payload"});
	ensure_table(db, "transcript_logs", kCreateTranscripts, {"id", "session_id", "seq", "ts", "kind", "payload"});
	ensure_table(db, "session_stats", kCreateStats, {"id", "session_id", "ts", "payload"});
	tx.commit();
}

SessionRepository::SessionRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::optional<SessionRow> SessionRepository::find_locked(const std::string& id) {
	auto stmt = db_.prepare(select_where("WHERE id = ?"));
	stmt.bind_all(id);
	return stmt.first(read_session);
}

bool SessionRepository::exists_locked(const std::string& id) {
	auto stmt = db_.prepare("SELECT 1 FROM sessions WHERE id = ?");
	stmt.bind_all(id);
	return stmt.first([](const Statement& s) { return s.column_int64(0); }).has_value();
}

std::optional<SessionRow> SessionRepository::find(const std::string& id) {
	const std::lock_guard lock(mutex_);
	return find_locked(id);
}

RegisterSessionResult SessionRepository::register_session(const RegisterSessionInput& input, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto existing = find_locked(input.id);
	if (!existing) {
		auto stmt = db_.prepare(
			"INSERT INTO sessions (id, provider, repo_path, repo_origin, branch, host, started_at, ended_at, status, "
			"last_seen_at, current_task, transcript_path, metadata, target_project, active_repos) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, NULL, 'active', ?, NULL, ?, ?, ?, ?)");
		stmt.bind_all(input.id, input.provider, input.repo_path, input.repo_origin,
			input.branch.value_or(std::nullopt), input.host, now_sec, now_sec,
			input.transcript_path.value_or(std::nullopt), input.metadata,
			input.target_project.value_or(std::nullopt), input.active_repos.value_or("[]"));
		stmt.run();
		auto row = find_locked(input.id);
		tx.commit();
		if (!row) throw std::logic_error("session vanished after insert");
		return {*row, true};
	}
	if (existing->provider != input.provider || existing->host != input.host ||
		existing->repo_path != input.repo_path || existing->repo_origin != input.repo_origin ||
		(input.target_project && existing->target_project != *input.target_project)) throw BindingConflict{};
	//再登録 (TS 版): active でなければ active に戻し、cwd 由来の列を写す。metadata は焼き直さない
	{
		auto stmt = db_.prepare(
			"UPDATE sessions SET status = 'active', last_seen_at = ?, repo_path = ?, repo_origin = ?, "
			"branch = COALESCE(?, branch), transcript_path = COALESCE(?, transcript_path), "
			"target_project = COALESCE(?, target_project), active_repos = COALESCE(?, active_repos) WHERE id = ?");
		stmt.bind_all(now_sec, input.repo_path, input.repo_origin, input.branch.value_or(std::nullopt),
			input.transcript_path.value_or(std::nullopt), input.target_project.value_or(std::nullopt),
			input.active_repos, input.id);
		stmt.run();
	}
	auto row = find_locked(input.id);
	tx.commit();
	if (!row) throw std::logic_error("session vanished after register");
	return {*row, false};
}

std::vector<SessionRow> SessionRepository::list(const std::optional<std::string>& status, std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select_where(
		"WHERE (? IS NULL OR status = ?) ORDER BY started_at DESC, id DESC LIMIT ?"));
	stmt.bind_all(status, status, limit);
	std::vector<SessionRow> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_session(s)); });
	return out;
}

std::vector<SessionRow> SessionRepository::list_active() {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select_where("WHERE status = 'active' ORDER BY started_at DESC, id DESC"));
	std::vector<SessionRow> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_session(s)); });
	return out;
}

void SessionRepository::revive_if_lost_locked(const SessionRow& row, std::int64_t now_sec) {
	if (row.status != "lost") return;
	auto stmt = db_.prepare("UPDATE sessions SET status = 'active', last_seen_at = ? WHERE id = ?");
	stmt.bind_all(now_sec, row.id);
	stmt.run();
	auto event = db_.prepare("INSERT INTO session_events (session_id, ts, kind, payload) VALUES (?, ?, 'revive', ?)");
	event.bind_all(row.id, now_sec,
		std::string(R"({"from":"lost","to":"active","reason":"live traffic received"})"));
	event.run();
}

std::optional<SessionRow> SessionRepository::patch(const std::string& id, const SessionPatch& patch, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto existing = find_locked(id);
	if (!existing) return std::nullopt;
	if ((patch.repo_path && existing->repo_path != *patch.repo_path) ||
		(patch.repo_origin && existing->repo_origin != *patch.repo_origin) ||
		(patch.target_project && existing->target_project != *patch.target_project)) throw BindingConflict{};
	auto stmt = db_.prepare(
		"UPDATE sessions SET current_task = COALESCE(?, current_task), branch = COALESCE(?, branch), "
		"repo_path = COALESCE(?, repo_path), repo_origin = CASE WHEN ? THEN ? ELSE repo_origin END, "
		"transcript_path = CASE WHEN ? THEN ? ELSE transcript_path END, "
		"target_project = CASE WHEN ? THEN ? ELSE target_project END, "
		"active_repos = COALESCE(?, active_repos), last_seen_at = ? WHERE id = ?");
	stmt.bind_all(patch.current_task, patch.branch, patch.repo_path,
		std::int64_t{patch.repo_origin.has_value() ? 1 : 0}, patch.repo_origin.value_or(std::nullopt),
		std::int64_t{patch.transcript_path.has_value() ? 1 : 0}, patch.transcript_path.value_or(std::nullopt),
		std::int64_t{patch.target_project.has_value() ? 1 : 0}, patch.target_project.value_or(std::nullopt),
		patch.active_repos, now_sec, id);
	stmt.run();
	revive_if_lost_locked(*existing, now_sec);
	auto row = find_locked(id);
	tx.commit();
	return row;
}

bool SessionRepository::merge_metadata(const std::string& id, const std::string& metadata_json) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(id);
	if (!existing) return false;
	const auto incoming = lapilli::json::try_parse(metadata_json);
	if (!incoming || !incoming->is_object()) return false;
	lapilli::Json merged = lapilli::Json::object();
	if (existing->metadata) {
		if (const auto current = lapilli::json::try_parse(*existing->metadata); current && current->is_object()) {
			merged = *current;
		}
	}
	for (auto it = incoming->begin(); it != incoming->end(); ++it) {
		if (it->is_null()) merged.erase(it.key());
		else merged[it.key()] = it.value();
	}
	auto stmt = db_.prepare("UPDATE sessions SET metadata = ? WHERE id = ?");
	stmt.bind_all(lapilli::json::stringify(merged), id);
	return stmt.run().changes == 1;
}

std::optional<SessionRow> SessionRepository::end(const std::string& id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	if (!exists_locked(id)) return std::nullopt;
	auto stmt = db_.prepare(
		"UPDATE sessions SET status = 'ended', ended_at = COALESCE(ended_at, ?), last_seen_at = ? WHERE id = ?");
	stmt.bind_all(now_sec, now_sec, id);
	stmt.run();
	return find_locked(id);
}

bool SessionRepository::session_end_done(const std::string& id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(id);
	if (!existing) return false;
	if (existing->status == "lost") {
		auto stmt = db_.prepare("UPDATE sessions SET status = 'ended', ended_at = ?, last_seen_at = ? WHERE id = ?");
		stmt.bind_all(now_sec, now_sec, id);
		stmt.run();
	}
	return true;
}

bool SessionRepository::touch(const std::string& id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE sessions SET last_seen_at = ? WHERE id = ? AND status = 'active'");
	stmt.bind_all(now_sec, id);
	if (stmt.run().changes == 1) return true;
	return exists_locked(id);
}

std::optional<std::int64_t> SessionRepository::ws_connected(const std::string& id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(id);
	if (!existing) return std::nullopt;
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare("UPDATE sessions SET ws_clients = ws_clients + 1, last_seen_at = ? WHERE id = ?");
	stmt.bind_all(now_sec, id);
	stmt.run();
	//WS の再接続は生存の証拠。lost に落ちた健全なセッションを active へ戻す (TS 版と同じ)
	revive_if_lost_locked(*existing, now_sec);
	const auto row = find_locked(id);
	tx.commit();
	return row ? std::optional<std::int64_t>(row->ws_clients) : std::nullopt;
}

std::optional<std::int64_t> SessionRepository::ws_disconnected(const std::string& id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	if (!exists_locked(id)) return std::nullopt;
	auto stmt = db_.prepare(
		"UPDATE sessions SET ws_clients = MAX(ws_clients - 1, 0), last_seen_at = ? WHERE id = ?");
	stmt.bind_all(now_sec, id);
	stmt.run();
	const auto row = find_locked(id);
	return row ? std::optional<std::int64_t>(row->ws_clients) : std::nullopt;
}

bool SessionRepository::append_event(const std::string& session_id, std::int64_t ts, const std::string& kind,
	const std::string& payload_json) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(session_id);
	if (!existing) return false;
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare("INSERT INTO session_events (session_id, ts, kind, payload) VALUES (?, ?, ?, ?)");
	stmt.bind_all(session_id, ts, kind, payload_json);
	stmt.run();
	auto heartbeat = db_.prepare("UPDATE sessions SET last_seen_at = ? WHERE id = ?");
	heartbeat.bind_all(ts, session_id);
	heartbeat.run();
	revive_if_lost_locked(*existing, ts);
	tx.commit();
	return true;
}

std::vector<SessionEventRow> SessionRepository::recent_events(const std::string& session_id, std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(
		"SELECT id, ts, kind, payload FROM session_events WHERE session_id = ? ORDER BY ts DESC, id DESC LIMIT ?");
	stmt.bind_all(session_id, limit);
	std::vector<SessionEventRow> out;
	stmt.for_each([&out](const Statement& s) {
		out.push_back({s.column_int64(0), s.column_int64(1), s.column_text(2), s.column_text(3)});
	});
	return out;
}

std::optional<bool> SessionRepository::append_transcript(const std::string& session_id, std::int64_t seq, std::int64_t ts,
	const std::string& kind, const std::string& payload_json) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(session_id);
	if (!existing) return std::nullopt;
	//(session_id, seq) の重複は冪等に流す (Lictor の再送)。保存できたときだけ persisted=true
	auto stmt = db_.prepare(
		"INSERT OR IGNORE INTO transcript_logs (session_id, seq, ts, kind, payload) VALUES (?, ?, ?, ?, ?)");
	stmt.bind_all(session_id, seq, ts, kind, payload_json);
	const bool persisted = stmt.run().changes == 1;
	if (existing->status == "active") {
		auto heartbeat = db_.prepare("UPDATE sessions SET last_seen_at = ? WHERE id = ?");
		heartbeat.bind_all(ts, session_id);
		heartbeat.run();
	}
	return persisted;
}

std::optional<std::int64_t> SessionRepository::append_stat(const std::string& session_id, std::int64_t ts,
	const std::string& payload_json) {
	const std::lock_guard lock(mutex_);
	const auto existing = find_locked(session_id);
	if (!existing) return std::nullopt;
	auto stmt = db_.prepare("INSERT INTO session_stats (session_id, ts, payload) VALUES (?, ?, ?)");
	stmt.bind_all(session_id, ts, payload_json);
	const auto result = stmt.run();
	if (existing->status == "active") {
		auto heartbeat = db_.prepare("UPDATE sessions SET last_seen_at = ? WHERE id = ?");
		heartbeat.bind_all(ts, session_id);
		heartbeat.run();
	}
	return result.last_insert_rowid;
}

SessionCounts SessionRepository::counts(const std::string& session_id) {
	const std::lock_guard lock(mutex_);
	const auto count = [this, &session_id](const char* table) {
		auto stmt = db_.prepare(std::string("SELECT COUNT(*) FROM ") + table + " WHERE session_id = ?");
		stmt.bind_all(session_id);
		return stmt.first([](const Statement& s) { return s.column_int64(0); }).value_or(0);
	};
	return {count("session_events"), count("transcript_logs"), count("session_stats")};
}

} // namespace concordia::sessions
