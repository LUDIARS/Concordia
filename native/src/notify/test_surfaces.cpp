// Domain: chat-platforms
// 審査の掲示の投稿の記録 (P7i)。説明は test_surfaces.hpp。
#include "notify/test_surfaces.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>

namespace concordia::notify {

namespace {

//TS 版 src/db/schema.ts の移行 42 と同じ文 (表と索引)
constexpr const char* kCreateTable = R"SQL(
      CREATE TABLE IF NOT EXISTS discord_test_surfaces (
        id             INTEGER PRIMARY KEY AUTOINCREMENT,
        scope          TEXT NOT NULL DEFAULT '',
        repo_origin    TEXT NOT NULL,
        pr_number      INTEGER NOT NULL,
        head_sha       TEXT NOT NULL,
        worktree_path  TEXT,
        thread_id      TEXT NOT NULL,
        status         TEXT NOT NULL DEFAULT 'open',
        created_at     INTEGER NOT NULL,
        closed_at      INTEGER,
        close_reason   TEXT,
        UNIQUE(scope, repo_origin, pr_number, head_sha, thread_id)
      );
      CREATE INDEX IF NOT EXISTS idx_discord_test_surfaces_open
        ON discord_test_surfaces(scope, status, repo_origin, pr_number);
    )SQL";

//移行 43・49・50・51 で足した列 (新しく作るときだけ同じ順で足す。ALTER の文も TS 版と同じ)
constexpr const char* kAddedColumns[] = {
	"content_hash TEXT",
	"qa_run_id TEXT",
	"run_state TEXT NOT NULL DEFAULT 'candidate'",
	"provider TEXT NOT NULL DEFAULT 'codex'",
	"model TEXT NOT NULL DEFAULT 'sol'",
	"effort TEXT NOT NULL DEFAULT 'xhigh'",
	"session_id TEXT",
	"local_pr_id TEXT",
	"controls_message_id TEXT",
	"repo_root_path TEXT",
	"head_branch TEXT",
	"check_status TEXT",
};

//同期が読む・書く列 (無ければ起動しない)
constexpr const char* kRequiredColumns[] = {"id", "scope", "repo_origin", "pr_number", "head_sha", "worktree_path", "thread_id", "status",
	"created_at", "closed_at", "close_reason", "content_hash", "run_state", "controls_message_id", "repo_root_path", "head_branch", "check_status",
	"session_id", "local_pr_id"};

constexpr const char* kColumns =
	"id, scope, repo_origin, pr_number, head_sha, repo_root_path, head_branch, worktree_path, thread_id, status, created_at, closed_at, "
	"close_reason, content_hash, run_state, controls_message_id, check_status, session_id, local_pr_id";

TestSurfaceRow read_row(const lapilli::sqlite::Statement& s) {
	TestSurfaceRow row;
	row.id = s.column_int64(0);
	row.scope = s.column_text(1);
	row.repo_origin = s.column_text(2);
	row.pr_number = s.column_int64(3);
	row.head_sha = s.column_text(4);
	row.repo_root_path = s.column_optional<std::string>(5);
	row.head_branch = s.column_optional<std::string>(6);
	row.worktree_path = s.column_optional<std::string>(7);
	row.thread_id = s.column_text(8);
	row.status = s.column_text(9);
	row.created_at = s.column_int64(10);
	row.closed_at = s.column_optional<std::int64_t>(11);
	row.close_reason = s.column_optional<std::string>(12);
	row.content_hash = s.column_optional<std::string>(13);
	row.run_state = s.column_text(14);
	row.controls_message_id = s.column_optional<std::string>(15);
	row.check_status = s.column_optional<std::string>(16);
	row.session_id = s.column_optional<std::string>(17);
	row.local_pr_id = s.column_optional<std::string>(18);
	return row;
}

void bind_optional(lapilli::sqlite::Statement& statement, int index, const std::optional<std::string>& value) {
	if (value) statement.bind_text(index, *value);
	else statement.bind_null(index);
}

} // namespace

void ensure_test_surface_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	const auto columns = db.table_columns("discord_test_surfaces");
	if (columns.empty()) {
		db.exec(kCreateTable);
		for (const char* ddl : kAddedColumns) db.exec(std::string("ALTER TABLE discord_test_surfaces ADD COLUMN ") + ddl);
	} else {
		std::string missing;
		for (const char* name : kRequiredColumns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + std::string(name);
		}
		if (!missing.empty()) throw TestSurfaceSchemaError("discord_test_surfaces lacks columns: " + missing);
	}
	tx.commit();
}

TestSurfaceRepository::TestSurfaceRepository(lapilli::sqlite::Database db, std::string scope, std::function<std::int64_t()> now_sec)
	: db_(std::move(db)), scope_(std::move(scope)), now_sec_(std::move(now_sec)) {
	if (!now_sec_) now_sec_ = [] { return shared::now_ms() / 1000; };
}

std::vector<RecordedPrKey> TestSurfaceRepository::list_recorded_pr_keys() {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT DISTINCT repo_origin, pr_number FROM discord_test_surfaces WHERE scope = ?");
	statement.bind_all(scope_);
	std::vector<RecordedPrKey> out;
	statement.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(RecordedPrKey{s.column_text(0), s.column_int64(1)}); });
	return out;
}

std::vector<TestSurfaceRow> TestSurfaceRepository::list(const char* status) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(std::string("SELECT ") + kColumns + " FROM discord_test_surfaces WHERE scope = ? AND status = ? ORDER BY created_at, id");
	statement.bind_all(scope_, std::string(status));
	std::vector<TestSurfaceRow> out;
	statement.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(read_row(s)); });
	return out;
}

std::vector<TestSurfaceRow> TestSurfaceRepository::list_open() { return list("open"); }
std::vector<TestSurfaceRow> TestSurfaceRepository::list_closed() { return list("closed"); }

std::optional<TestSurfaceRow> TestSurfaceRepository::find_open(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(std::string("SELECT ") + kColumns + " FROM discord_test_surfaces WHERE id = ? AND scope = ? AND status = 'open'");
	statement.bind_all(id, scope_);
	return statement.first(read_row);
}

TestSurfaceRow TestSurfaceRepository::create(const TestSurfaceCreate& input) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(INSERT INTO discord_test_surfaces
           (scope, repo_origin, pr_number, head_sha, repo_root_path, head_branch,
            worktree_path, thread_id, status, created_at, content_hash, check_status)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'open', ?, ?, ?))SQL");
	statement.bind_text(1, scope_);
	statement.bind_text(2, input.repo_origin);
	statement.bind_int64(3, input.pr_number);
	statement.bind_text(4, input.head_sha);
	statement.bind_text(5, input.repo_root_path);
	statement.bind_text(6, input.head_branch);
	bind_optional(statement, 7, input.worktree_path);
	statement.bind_text(8, input.thread_id);
	statement.bind_int64(9, now_sec_());
	bind_optional(statement, 10, input.content_hash);
	bind_optional(statement, 11, input.check_status);
	statement.run();
	const auto id = db_.last_insert_rowid();
	auto select = db_.prepare(std::string("SELECT ") + kColumns + " FROM discord_test_surfaces WHERE id = ?");
	select.bind_all(id);
	auto row = select.first(read_row);
	if (!row) throw std::runtime_error("discord_test_surfaces insert returned no row");
	return std::move(*row);
}

void TestSurfaceRepository::update_content(std::int64_t id, const std::string& head_sha, const std::optional<std::string>& content_hash,
	const std::optional<std::string>& check_status) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(UPDATE discord_test_surfaces
         SET head_sha = ?, content_hash = ?, check_status = ?
         WHERE id = ? AND scope = ? AND status = 'open')SQL");
	statement.bind_text(1, head_sha);
	bind_optional(statement, 2, content_hash);
	bind_optional(statement, 3, check_status);
	statement.bind_int64(4, id);
	statement.bind_text(5, scope_);
	statement.run();
}

void TestSurfaceRepository::close(std::int64_t id, const std::string& reason) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(UPDATE discord_test_surfaces
         SET status = 'closed', closed_at = ?, close_reason = ?
         WHERE id = ? AND scope = ? AND status = 'open')SQL");
	statement.bind_all(now_sec_(), reason, id, scope_);
	statement.run();
}

void TestSurfaceRepository::set_controls_message_id(std::int64_t id, const std::string& message_id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("UPDATE discord_test_surfaces SET controls_message_id = ? WHERE id = ? AND scope = ?");
	statement.bind_all(message_id, id, scope_);
	statement.run();
}

void TestSurfaceRepository::clear_controls_message_id(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("UPDATE discord_test_surfaces SET controls_message_id = NULL WHERE id = ? AND scope = ?");
	statement.bind_all(id, scope_);
	statement.run();
}

void TestSurfaceRepository::set_local_pr_id(std::int64_t id, const std::string& local_pr_id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("UPDATE discord_test_surfaces SET local_pr_id = ? WHERE id = ? AND scope = ? AND status = 'open'");
	statement.bind_all(local_pr_id, id, scope_);
	statement.run();
}

bool TestSurfaceRepository::claim_merge(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(UPDATE discord_test_surfaces SET run_state = 'merging'
         WHERE id = ? AND scope = ? AND status = 'open'
           AND check_status = 'test_ok' AND run_state IN ('candidate', 'testing'))SQL");
	statement.bind_all(id, scope_);
	statement.run();
	return db_.changes() == 1;
}

void TestSurfaceRepository::release_merge(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(UPDATE discord_test_surfaces
         SET run_state = CASE WHEN session_id IS NULL THEN 'candidate' ELSE 'testing' END
         WHERE id = ? AND scope = ? AND status = 'open' AND run_state = 'merging')SQL");
	statement.bind_all(id, scope_);
	statement.run();
}

void TestSurfaceRepository::mark_merged(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(UPDATE discord_test_surfaces SET run_state = 'merged'
         WHERE id = ? AND scope = ? AND status = 'open'
           AND run_state IN ('candidate', 'testing', 'merging'))SQL");
	statement.bind_all(id, scope_);
	statement.run();
}

} // namespace concordia::notify
