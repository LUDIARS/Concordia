// Domain: governance
// PR の記録と Revisor の設定の表 (TS 版 pr-records-repo.ts・revisor-config-repo.ts・schema.ts の写し)。説明は records.hpp。
#include "pr/records.hpp"

#include <algorithm>
#include <chrono>

namespace concordia::pr {

using lapilli::json::Json;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

//TS 版 schema.ts の baseline (41) の DDL そのもの (sqlite_master に残る文を TS 版と揃える)
constexpr const char* kCreatePrRecords = R"SQL(CREATE TABLE IF NOT EXISTS pr_records (
    id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    repo_origin        TEXT NOT NULL,                 -- 正規化した owner/repo (例 LUDIARS/Concordia)
    repo_path          TEXT,                          -- ローカル判別補助 (任意)
    number             INTEGER NOT NULL,              -- PR 番号
    title              TEXT NOT NULL DEFAULT '',
    url                TEXT,
    head_branch        TEXT,
    base_branch        TEXT,
    state              TEXT NOT NULL DEFAULT 'open',  -- draft | open | merged | closed
    ci_status          TEXT NOT NULL DEFAULT 'unknown', -- unknown | pending | success | failure
    review_state       TEXT NOT NULL DEFAULT 'none',  -- none | needs_review | reviewing | approved | changes_requested
    author_session_id  TEXT,                          -- 誰 (どの session) が作ったか
    persona_id         TEXT,                          -- 旧 persona 機構の遺構 (常に NULL。SQLite 列 drop 回避のため残置)
    persona_name       TEXT,                          -- 同上
    additions          INTEGER,
    deletions          INTEGER,
    changed_files      INTEGER,
    note               TEXT,
    created_at         INTEGER NOT NULL,              -- Concordia が最初に観測した時刻 (秒)
    updated_at         INTEGER NOT NULL,
    merged_at          INTEGER,
    closed_at          INTEGER,
    UNIQUE(repo_origin, number)
  ))SQL";
//移行 42 (pr-records-head-sha)
constexpr const char* kAddHeadSha = "ALTER TABLE pr_records ADD COLUMN head_sha TEXT";
constexpr const char* kIndexes[] = {
	"CREATE INDEX IF NOT EXISTS idx_pr_records_state ON pr_records(state, updated_at DESC)",
	"CREATE INDEX IF NOT EXISTS idx_pr_records_author ON pr_records(author_session_id, updated_at DESC)",
	"CREATE INDEX IF NOT EXISTS idx_pr_records_repo ON pr_records(repo_origin, state)",
};
//移行 47 (revisor-config)
constexpr const char* kCreateRevisorConfig = R"SQL(CREATE TABLE IF NOT EXISTS revisor_config (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
  ))SQL";

const std::vector<std::string> kPrColumns = {"id", "repo_origin", "repo_path", "number", "title", "url", "head_branch",
	"base_branch", "state", "ci_status", "review_state", "author_session_id", "persona_id", "persona_name", "additions",
	"deletions", "changed_files", "note", "created_at", "updated_at", "merged_at", "closed_at", "head_sha"};

std::string select_all() {
	std::string out = "SELECT ";
	for (std::size_t i = 0; i < kPrColumns.size(); ++i) out += (i ? ", " : "") + kPrColumns[i];
	return out + " FROM pr_records";
}

void verify_columns(Database& db, const char* table, const std::vector<std::string>& required, const std::vector<std::string>& columns) {
	std::string missing;
	for (const auto& name : required) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
	}
	(void)db;
	if (!missing.empty()) throw PrSchemaError(std::string(table) + " lacks columns: " + missing + " (apply the TS migrations first)");
}

std::optional<std::string> opt_text(const Statement& s, int i) { return s.column_optional<std::string>(i); }
std::optional<std::int64_t> opt_int(const Statement& s, int i) { return s.column_optional<std::int64_t>(i); }

PrRecord read_row(const Statement& s) {
	PrRecord row;
	row.id = s.column_int64(0);
	row.repo_origin = s.column_text(1);
	row.repo_path = opt_text(s, 2);
	row.number = s.column_int64(3);
	row.title = s.column_text(4);
	row.url = opt_text(s, 5);
	row.head_branch = opt_text(s, 6);
	row.base_branch = opt_text(s, 7);
	row.state = s.column_text(8);
	row.ci_status = s.column_text(9);
	row.review_state = s.column_text(10);
	row.author_session_id = opt_text(s, 11);
	row.persona_id = opt_text(s, 12);
	row.persona_name = opt_text(s, 13);
	row.additions = opt_int(s, 14);
	row.deletions = opt_int(s, 15);
	row.changed_files = opt_int(s, 16);
	row.note = opt_text(s, 17);
	row.created_at = s.column_int64(18);
	row.updated_at = s.column_int64(19);
	row.merged_at = opt_int(s, 20);
	row.closed_at = opt_int(s, 21);
	row.head_sha = opt_text(s, 22);
	return row;
}

template <class T>
Json opt_json(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

std::vector<PrRecord> read_all(Statement& statement) {
	std::vector<PrRecord> out;
	statement.for_each([&](const Statement& s) { out.push_back(read_row(s)); });
	return out;
}

std::int64_t wall_now_sec() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

void ensure_pr_schema(Database& db) {
	const auto columns = db.table_columns("pr_records");
	if (columns.empty()) {
		db.exec(kCreatePrRecords);
		db.exec(kAddHeadSha);
		for (const char* index : kIndexes) db.exec(index);
	} else {
		verify_columns(db, "pr_records", kPrColumns, columns);
	}
	const auto config_columns = db.table_columns("revisor_config");
	if (config_columns.empty()) {
		db.exec(kCreateRevisorConfig);
	} else {
		verify_columns(db, "revisor_config", {"key", "value"}, config_columns);
	}
}

Json record_json(const PrRecord& row) {
	Json out = Json::object();
	out["id"] = row.id;
	out["repo_origin"] = row.repo_origin;
	out["repo_path"] = opt_json(row.repo_path);
	out["number"] = row.number;
	out["title"] = row.title;
	out["url"] = opt_json(row.url);
	out["head_branch"] = opt_json(row.head_branch);
	out["base_branch"] = opt_json(row.base_branch);
	out["state"] = row.state;
	out["ci_status"] = row.ci_status;
	out["review_state"] = row.review_state;
	out["author_session_id"] = opt_json(row.author_session_id);
	out["persona_id"] = opt_json(row.persona_id);
	out["persona_name"] = opt_json(row.persona_name);
	out["additions"] = opt_json(row.additions);
	out["deletions"] = opt_json(row.deletions);
	out["changed_files"] = opt_json(row.changed_files);
	out["note"] = opt_json(row.note);
	out["created_at"] = row.created_at;
	out["updated_at"] = row.updated_at;
	out["merged_at"] = opt_json(row.merged_at);
	out["closed_at"] = opt_json(row.closed_at);
	out["head_sha"] = opt_json(row.head_sha);
	return out;
}

Json records_json(const std::vector<PrRecord>& rows) {
	Json out = Json::array();
	for (const auto& row : rows) out.push_back(record_json(row));
	return out;
}

PrRecordsRepository::PrRecordsRepository(Database db, std::function<std::int64_t()> now_sec)
	: db_(std::move(db)), now_sec_(std::move(now_sec)) {}

std::int64_t PrRecordsRepository::now() const { return now_sec_ ? now_sec_() : wall_now_sec(); }

std::optional<PrRecord> PrRecordsRepository::find_locked(const std::string& repo_origin, std::int64_t number) {
	auto statement = db_.prepare(select_all() + " WHERE repo_origin = ? AND number = ?");
	statement.bind_all(repo_origin, number);
	return statement.first([](const Statement& s) { return read_row(s); });
}

std::optional<PrRecord> PrRecordsRepository::find_by_key(const std::string& repo_origin, std::int64_t number) {
	const std::lock_guard lock(mutex_);
	return find_locked(repo_origin, number);
}

PrRecord PrRecordsRepository::upsert_from_stat(const UpsertInput& input) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto now_sec = now();
	const auto existing = find_locked(input.repo_origin, input.number);
	if (!existing) {
		auto insert = db_.prepare(R"SQL(INSERT INTO pr_records
               (repo_origin, repo_path, number, title, url, head_branch, head_sha, base_branch,
                state, ci_status, review_state,
                author_session_id, persona_id, persona_name,
                created_at, updated_at)
             VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'open', 'unknown', 'needs_review', ?, ?, ?, ?, ?))SQL");
		insert.bind_all(input.repo_origin, input.repo_path, input.number, input.title.value_or(""), input.url, input.head_branch,
			input.head_sha, input.base_branch, input.author_session_id, input.persona_id, input.persona_name, now_sec, now_sec);
		insert.run();
	} else {
		//欠けている属性だけを補う。state は触らない
		auto update = db_.prepare(R"SQL(UPDATE pr_records SET
             title = CASE WHEN ? <> '' THEN ? ELSE title END,
             url = COALESCE(?, url),
             head_branch = COALESCE(?, head_branch),
             head_sha = COALESCE(?, head_sha),
             base_branch = COALESCE(?, base_branch),
             repo_path = COALESCE(?, repo_path),
             author_session_id = COALESCE(author_session_id, ?),
             persona_id = COALESCE(persona_id, ?),
             persona_name = COALESCE(persona_name, ?),
             updated_at = ?
           WHERE id = ?)SQL");
		const std::string title = input.title.value_or("");
		update.bind_all(title, title, input.url, input.head_branch, input.head_sha, input.base_branch, input.repo_path,
			input.author_session_id, input.persona_id, input.persona_name, now_sec, existing->id);
		update.run();
	}
	auto row = find_locked(input.repo_origin, input.number);
	tx.commit();
	return *row;
}

bool PrRecordsRepository::reconcile(const ReconcileInput& input) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto existing = find_locked(input.repo_origin, input.number);
	if (!existing) return false;
	std::vector<std::string> sets;
	std::vector<std::function<void(Statement&, int)>> binders;
	const auto set_text = [&](const char* column, const std::optional<std::optional<std::string>>& value) {
		if (!value) return;
		sets.push_back(std::string(column) + " = ?");
		binders.push_back([v = *value](Statement& s, int i) { s.bind(i, v); });
	};
	const auto set_int = [&](const char* column, const std::optional<std::optional<std::int64_t>>& value) {
		if (!value) return;
		sets.push_back(std::string(column) + " = ?");
		binders.push_back([v = *value](Statement& s, int i) { s.bind(i, v); });
	};
	const auto plain = [](const std::optional<std::string>& value) -> std::optional<std::optional<std::string>> {
		if (!value) return std::nullopt;
		return std::optional<std::string>(*value);
	};
	set_text("title", input.title && !input.title->empty() ? plain(input.title) : std::nullopt);
	set_text("url", input.url);
	set_text("head_branch", input.head_branch);
	set_text("head_sha", input.head_sha);
	set_text("base_branch", input.base_branch);
	set_text("state", plain(input.state));
	set_text("ci_status", plain(input.ci_status));
	set_text("review_state", plain(input.review_state));
	set_int("additions", input.additions);
	set_int("deletions", input.deletions);
	set_int("changed_files", input.changed_files);
	set_int("merged_at", input.merged_at);
	set_int("closed_at", input.closed_at);
	if (sets.empty()) return false;
	std::string sql = "UPDATE pr_records SET ";
	for (const auto& s : sets) sql += s + ", ";
	sql += "updated_at = ? WHERE id = ?";
	auto update = db_.prepare(sql);
	int index = 1;
	for (const auto& bind : binders) bind(update, index++);
	update.bind(index++, now());
	update.bind(index, existing->id);
	update.run();
	tx.commit();
	return true;
}

std::vector<PrRecord> PrRecordsRepository::list_active() {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(select_all() + " WHERE state IN ('open','draft') ORDER BY updated_at DESC");
	return read_all(statement);
}

std::vector<PrRecord> PrRecordsRepository::list_recently_merged(std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(select_all() + " WHERE state = 'merged'\n         ORDER BY COALESCE(merged_at, updated_at) DESC LIMIT ?");
	statement.bind_all(limit);
	return read_all(statement);
}

std::vector<PrRecord> PrRecordsRepository::list(const ListOptions& options) {
	std::vector<std::string> where;
	std::vector<std::string> args;
	if (!options.states.empty()) {
		std::string marks;
		for (std::size_t i = 0; i < options.states.size(); ++i) marks += i ? ",?" : "?";
		where.push_back("state IN (" + marks + ")");
		args.insert(args.end(), options.states.begin(), options.states.end());
	}
	if (options.repo_origin && !options.repo_origin->empty()) {
		where.push_back("repo_origin = ?");
		args.push_back(*options.repo_origin);
	}
	if (options.author_session_id && !options.author_session_id->empty()) {
		where.push_back("author_session_id = ?");
		args.push_back(*options.author_session_id);
	}
	const std::int64_t limit = std::max<std::int64_t>(1, std::min<std::int64_t>(500, options.limit.value_or(200)));
	std::string sql = select_all();
	for (std::size_t i = 0; i < where.size(); ++i) sql += (i ? " AND " : " WHERE ") + where[i];
	sql += " ORDER BY updated_at DESC LIMIT ?";
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(sql);
	int index = 1;
	for (const auto& arg : args) statement.bind(index++, arg);
	statement.bind(index, limit);
	return read_all(statement);
}

std::vector<std::string> PrRecordsRepository::distinct_active_origins() {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT DISTINCT repo_origin FROM pr_records WHERE state IN ('open','draft')");
	std::vector<std::string> out;
	statement.for_each([&](const Statement& s) { out.push_back(s.column_text(0)); });
	return out;
}

RevisorConfigRepository::RevisorConfigRepository(Database db) : db_(std::move(db)) {}

std::optional<std::string> RevisorConfigRepository::get(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT value FROM revisor_config WHERE key = ?");
	statement.bind_all(key);
	return statement.first([](const Statement& s) { return s.column_text(0); });
}

} // namespace concordia::pr
