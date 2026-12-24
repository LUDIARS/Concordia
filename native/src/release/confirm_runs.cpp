// Domain: governance
#include "release/confirm_runs.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <limits>

namespace concordia::release {

using lapilli::Json;

namespace {

//TS 版 src/db/schema.ts と同じ形 (移行の基準 41)
constexpr const char* kCreateConfirmRuns = R"SQL(CREATE TABLE IF NOT EXISTS confirm_runs (
    id               TEXT    PRIMARY KEY,
    repo_origin      TEXT    NOT NULL,           -- owner/repo (例 LUDIARS/Concordia)
    repo_name        TEXT    NOT NULL,           -- ローカルクローンのディレクトリ名
    service_code     TEXT,                       -- Excubitor のサービスコード (null = 起動を伴わない)
    pr_number        INTEGER NOT NULL,
    pr_title         TEXT    NOT NULL DEFAULT '',
    pr_url           TEXT,
    develop_sha      TEXT,                       -- マージ後の develop HEAD (判明していれば)
    start_approved_by TEXT,                      -- develop 起動を承認した principal
    promotion_approved_by TEXT,                  -- main 昇格を承認した別 principal
    status           TEXT    NOT NULL,           -- pending | confirming | confirmed | rejected | failed
    memoria_task_id  INTEGER,                    -- Memoria に積んだ確認タスク (null = 連携失敗)
    error            TEXT,
    created_at       INTEGER NOT NULL,
    updated_at       INTEGER NOT NULL,
    UNIQUE(repo_origin, pr_number)
  ))SQL";
constexpr const char* kIndexStatus = R"SQL(CREATE INDEX IF NOT EXISTS idx_confirm_runs_status
     ON confirm_runs(status, created_at))SQL";
constexpr const char* kIndexService = R"SQL(CREATE INDEX IF NOT EXISTS idx_confirm_runs_service
     ON confirm_runs(service_code, status))SQL";
//TS 版 src/db/taskflow-v3-instructions.ts
constexpr const char* kAddActioTaskRef = "ALTER TABLE confirm_runs ADD COLUMN actio_task_ref TEXT";

const std::vector<std::string> kColumns = {"id", "repo_origin", "repo_name", "service_code", "pr_number", "pr_title", "pr_url",
	"develop_sha", "start_approved_by", "promotion_approved_by", "status", "memoria_task_id", "error", "created_at", "updated_at"};

constexpr const char* kSelect =
	"SELECT id, repo_origin, repo_name, service_code, pr_number, pr_title, pr_url, develop_sha, start_approved_by, promotion_approved_by, "
	"status, memoria_task_id, error, created_at, updated_at, actio_task_ref FROM confirm_runs";

constexpr std::size_t kSummaryLimit = 120;

ConfirmRun read_row(const lapilli::sqlite::Statement& s) {
	ConfirmRun run;
	run.id = s.column_text(0);
	run.repo_origin = s.column_text(1);
	run.repo_name = s.column_text(2);
	run.service_code = s.column_optional<std::string>(3);
	run.pr_number = s.column_int64(4);
	run.pr_title = s.column_optional<std::string>(5).value_or("");
	run.pr_url = s.column_optional<std::string>(6);
	run.develop_sha = s.column_optional<std::string>(7);
	run.start_approved_by = s.column_optional<std::string>(8);
	run.promotion_approved_by = s.column_optional<std::string>(9);
	run.status = s.column_text(10);
	run.memoria_task_id = s.column_optional<std::int64_t>(11);
	run.error = s.column_optional<std::string>(12);
	run.created_at = s.column_int64(13);
	run.updated_at = s.column_int64(14);
	run.actio_task_ref = s.column_optional<std::string>(15);
	return run;
}

void bind_json(lapilli::sqlite::Statement& statement, const std::vector<Json>& args) {
	int index = 0;
	for (const auto& value : args) {
		++index;
		if (value.is_null()) statement.bind_null(index);
		else if (value.is_number_integer()) statement.bind_int64(index, value.get<std::int64_t>());
		else statement.bind_text(index, value.get<std::string>());
	}
}

Json optional_text(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

} // namespace

Json confirm_run_json(const ConfirmRun& run) {
	Json out = Json::object();
	out["id"] = run.id;
	out["repo_origin"] = run.repo_origin;
	out["repo_name"] = run.repo_name;
	out["service_code"] = optional_text(run.service_code);
	out["pr_number"] = run.pr_number;
	out["pr_title"] = run.pr_title;
	out["pr_url"] = optional_text(run.pr_url);
	out["develop_sha"] = optional_text(run.develop_sha);
	out["start_approved_by"] = optional_text(run.start_approved_by);
	out["promotion_approved_by"] = optional_text(run.promotion_approved_by);
	out["status"] = run.status;
	out["memoria_task_id"] = run.memoria_task_id ? Json(*run.memoria_task_id) : Json(nullptr);
	out["error"] = optional_text(run.error);
	out["created_at"] = run.created_at;
	out["updated_at"] = run.updated_at;
	out["actio_task_ref"] = optional_text(run.actio_task_ref);
	return out;
}

void ensure_confirm_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	auto columns = db.table_columns("confirm_runs");
	if (columns.empty()) {
		db.exec(kCreateConfirmRuns);
		columns = db.table_columns("confirm_runs");
	} else {
		std::string missing;
		for (const auto& name : kColumns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw ConfirmSchemaError("confirm_runs lacks columns: " + missing);
	}
	db.exec(kIndexStatus);
	db.exec(kIndexService);
	if (std::find(columns.begin(), columns.end(), "actio_task_ref") == columns.end()) db.exec(kAddActioTaskRef);
	tx.commit();
}

ConfirmRunsRepository::ConfirmRunsRepository(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms, std::function<std::string()> new_id)
	: db_(std::move(db)), now_ms_(std::move(now_ms)), new_id_(std::move(new_id)) {
	if (!new_id_) new_id_ = [] { return shared::random_uuid(); };
}

std::vector<ConfirmRun> ConfirmRunsRepository::query_locked(const std::string& sql, const std::vector<Json>& args) {
	std::vector<ConfirmRun> out;
	auto statement = db_.prepare(sql);
	bind_json(statement, args);
	statement.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(read_row(s)); });
	return out;
}

std::optional<ConfirmRun> ConfirmRunsRepository::find_locked(const std::string& id) {
	auto rows = query_locked(std::string(kSelect) + " WHERE id = ?", {Json(id)});
	if (rows.empty()) return std::nullopt;
	return std::move(rows.front());
}

void ConfirmRunsRepository::exec_locked(const std::string& sql, const std::vector<Json>& args) {
	auto statement = db_.prepare(sql);
	bind_json(statement, args);
	statement.run();
}

ConfirmRunsRepository::Created ConfirmRunsRepository::create_if_absent(const CreateConfirmRunInput& input) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto existing = query_locked(std::string(kSelect) + " WHERE repo_origin = ? AND pr_number = ?", {Json(input.repo_origin), Json(input.pr_number)});
	if (!existing.empty()) {
		tx.commit();
		return {std::move(existing.front()), false};
	}
	const auto id = new_id_();
	const auto now = now_ms_();
	exec_locked(R"SQL(INSERT INTO confirm_runs(
          id, repo_origin, repo_name, service_code, pr_number, pr_title, pr_url,
          develop_sha, status, memoria_task_id, error, created_at, updated_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'pending', NULL, NULL, ?, ?))SQL",
		{Json(id), Json(input.repo_origin), Json(input.repo_name), optional_text(input.service_code), Json(input.pr_number), Json(input.pr_title),
			optional_text(input.pr_url), optional_text(input.develop_sha), Json(now), Json(now)});
	auto row = find_locked(id);
	tx.commit();
	return {std::move(*row), true};
}

std::optional<ConfirmRun> ConfirmRunsRepository::find(const std::string& id) {
	const std::lock_guard lock(mutex_);
	return find_locked(id);
}

std::optional<ConfirmRun> ConfirmRunsRepository::find_by_pr(const std::string& repo_origin, std::int64_t pr_number) {
	const std::lock_guard lock(mutex_);
	auto rows = query_locked(std::string(kSelect) + " WHERE repo_origin = ? AND pr_number = ?", {Json(repo_origin), Json(pr_number)});
	if (rows.empty()) return std::nullopt;
	return std::move(rows.front());
}

std::vector<ConfirmRun> ConfirmRunsRepository::list_open() {
	const std::lock_guard lock(mutex_);
	return query_locked(std::string(kSelect) + " WHERE status IN ('pending', 'confirming') ORDER BY created_at ASC", {});
}

std::vector<ConfirmRun> ConfirmRunsRepository::list_open_for_service(const std::string& service_code) {
	const std::lock_guard lock(mutex_);
	return query_locked(std::string(kSelect) + " WHERE service_code = ? AND status IN ('pending', 'confirming') ORDER BY created_at ASC",
		{Json(service_code)});
}

std::vector<ConfirmRun> ConfirmRunsRepository::list_recent(std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	return query_locked(std::string(kSelect) + " ORDER BY created_at DESC LIMIT ?", {Json(limit)});
}

std::optional<ConfirmRun> ConfirmRunsRepository::set_status(const std::string& id, const std::string& status, const ErrorUpdate& error) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto row = find_locked(id);
	if (!row) {
		tx.commit();
		return std::nullopt;
	}
	const auto next_error = error.keep ? row->error : error.value;
	exec_locked("UPDATE confirm_runs SET status = ?, error = ?, updated_at = ? WHERE id = ?", {Json(status), optional_text(next_error), Json(now_ms_()), Json(id)});
	auto updated = find_locked(id);
	tx.commit();
	return updated;
}

void ConfirmRunsRepository::set_actio_task_reference(const std::string& id, const std::string& reference) {
	const std::lock_guard lock(mutex_);
	exec_locked("UPDATE confirm_runs SET actio_task_ref = ?, updated_at = ? WHERE id = ?", {Json(reference), Json(now_ms_()), Json(id)});
}

void ConfirmRunsRepository::set_develop_sha(const std::string& id, const std::optional<std::string>& sha) {
	const std::lock_guard lock(mutex_);
	exec_locked("UPDATE confirm_runs SET develop_sha = ?, updated_at = ? WHERE id = ?", {optional_text(sha), Json(now_ms_()), Json(id)});
}

void ConfirmRunsRepository::set_start_approval(const std::string& id, const std::string& principal) {
	const std::lock_guard lock(mutex_);
	exec_locked("UPDATE confirm_runs SET start_approved_by = ?, promotion_approved_by = NULL, updated_at = ? WHERE id = ?",
		{Json(principal), Json(now_ms_()), Json(id)});
}

void ConfirmRunsRepository::set_promotion_approval(const std::string& id, const std::string& principal) {
	const std::lock_guard lock(mutex_);
	exec_locked("UPDATE confirm_runs SET promotion_approved_by = ?, updated_at = ? WHERE id = ?", {Json(principal), Json(now_ms_()), Json(id)});
}

std::string confirm_pending_summary(const ConfirmRun& run) {
	const std::string text = std::string(run.status == "pending" ? "起動承認待ち" : "昇格承認待ち") + ": " + run.repo_origin + "#" +
		std::to_string(run.pr_number) + " " + run.pr_title;
	//空白をまとめて前後を落とす (切らない)。長さは TS 版と同じく UTF-16 で数える
	const std::string flat = shared::clip_text(text, std::numeric_limits<std::size_t>::max());
	if (lapilli::text::js_length(flat) <= kSummaryLimit) return flat;
	return lapilli::text::js_slice(flat, 0, static_cast<long long>(kSummaryLimit - 1)) + "\xE2\x80\xA6";
}

std::vector<control_cards::CardSourceItem> confirm_pending_cards(const std::vector<ConfirmRun>& open) {
	std::vector<control_cards::CardSourceItem> out;
	for (const auto& run : open) {
		if (run.status != "pending" && run.status != "confirming") continue;
		control_cards::CardSourceItem item;
		item.source_kind = kConfirmPendingSource;
		item.source_key = std::string(kConfirmPendingSource) + ":" + run.id;
		item.card_kind = control_cards::CardKind::human_judgment;
		item.summary = confirm_pending_summary(run);
		item.raised_at = run.created_at;
		item.link = "/v1/confirm";
		out.push_back(std::move(item));
	}
	return out;
}

} // namespace concordia::release
