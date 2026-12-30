// Domain: chat-platforms
// 審査レポートの配送の受領の台帳 (P7j)。説明は review_report_receipts.hpp。
#include "notify/review_report_receipts.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>

namespace concordia::notify {

namespace {

//TS 版 src/db/schema.ts の移行 107 と同じ文
constexpr const char* kCreateReceipts = R"SQL(CREATE TABLE IF NOT EXISTS discord_review_report_receipts (
      scope        TEXT NOT NULL DEFAULT '',
      thread_id    TEXT NOT NULL,
      report_key   TEXT NOT NULL,
      state        TEXT NOT NULL CHECK (state IN ('pending', 'delivered')),
      message_id   TEXT,
      attempted_at INTEGER NOT NULL,
      PRIMARY KEY (scope, thread_id, report_key)
    ))SQL";
constexpr const char* kCreateThreads = R"SQL(CREATE TABLE IF NOT EXISTS discord_review_report_threads (
      scope                       TEXT NOT NULL DEFAULT '',
      thread_id                   TEXT NOT NULL,
      legacy_receipts_imported_at INTEGER NOT NULL,
      PRIMARY KEY (scope, thread_id)
    ))SQL";

constexpr const char* kInsertDelivered = R"SQL(INSERT INTO discord_review_report_receipts
       (scope, thread_id, report_key, state, message_id, attempted_at)
     VALUES (?, ?, ?, 'delivered', ?, ?)
     ON CONFLICT(scope, thread_id, report_key) DO UPDATE
       SET state = 'delivered',
           message_id = COALESCE(excluded.message_id, discord_review_report_receipts.message_id))SQL";

void require_columns(lapilli::sqlite::Database& db, const char* table, std::initializer_list<const char*> names) {
	const auto columns = db.table_columns(table);
	std::string missing;
	for (const char* name : names) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + std::string(name);
	}
	if (!missing.empty()) throw ReviewReportSchemaError(std::string(table) + " lacks columns: " + missing);
}

} // namespace

void ensure_review_report_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	if (db.table_columns("discord_review_report_receipts").empty()) db.exec(kCreateReceipts);
	if (db.table_columns("discord_review_report_threads").empty()) db.exec(kCreateThreads);
	require_columns(db, "discord_review_report_receipts", {"scope", "thread_id", "report_key", "state", "message_id", "attempted_at"});
	require_columns(db, "discord_review_report_threads", {"scope", "thread_id", "legacy_receipts_imported_at"});
	tx.commit();
}

ReviewReportReceiptRepository::ReviewReportReceiptRepository(lapilli::sqlite::Database db, std::string scope, std::function<std::int64_t()> now_ms)
	: db_(std::move(db)), scope_(std::move(scope)), now_ms_(std::move(now_ms)) {
	if (!now_ms_) now_ms_ = [] { return shared::now_ms(); };
}

std::vector<ReportReceipt> ReviewReportReceiptRepository::list(const std::string& thread_id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(SELECT report_key, state, message_id, attempted_at
           FROM discord_review_report_receipts
          WHERE scope = ? AND thread_id = ?
          ORDER BY attempted_at, report_key)SQL");
	statement.bind_all(scope_, thread_id);
	std::vector<ReportReceipt> out;
	statement.for_each([&out](const lapilli::sqlite::Statement& s) {
		out.push_back(ReportReceipt{s.column_text(0), s.column_text(1), s.column_optional<std::string>(2), s.column_int64(3)});
	});
	return out;
}

bool ReviewReportReceiptRepository::has_imported_legacy_receipts(const std::string& thread_id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT 1 AS found FROM discord_review_report_threads WHERE scope = ? AND thread_id = ?");
	statement.bind_all(scope_, thread_id);
	return statement.first([](const lapilli::sqlite::Statement&) { return true; }).value_or(false);
}

void ReviewReportReceiptRepository::insert_delivered(const std::string& thread_id, const std::string& report_key,
	const std::optional<std::string>& message_id, std::int64_t at) {
	auto statement = db_.prepare(kInsertDelivered);
	statement.bind_text(1, scope_);
	statement.bind_text(2, thread_id);
	statement.bind_text(3, report_key);
	if (message_id) statement.bind_text(4, *message_id);
	else statement.bind_null(4);
	statement.bind_int64(5, at);
	statement.run();
}

void ReviewReportReceiptRepository::import_legacy_receipts(const std::string& thread_id, const std::vector<std::string>& report_keys) {
	const std::lock_guard lock(mutex_);
	const auto at = now_ms_();
	lapilli::sqlite::Transaction tx(db_, lapilli::sqlite::TransactionMode::immediate);
	for (const auto& key : report_keys) insert_delivered(thread_id, key, std::nullopt, at);
	auto statement = db_.prepare(R"SQL(INSERT INTO discord_review_report_threads (scope, thread_id, legacy_receipts_imported_at)
           VALUES (?, ?, ?)
           ON CONFLICT(scope, thread_id) DO NOTHING)SQL");
	statement.bind_all(scope_, thread_id, at);
	statement.run();
	tx.commit();
}

void ReviewReportReceiptRepository::mark_pending(const std::string& thread_id, const std::string& report_key, std::int64_t attempted_at_ms) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(INSERT INTO discord_review_report_receipts
           (scope, thread_id, report_key, state, message_id, attempted_at)
         VALUES (?, ?, ?, 'pending', NULL, ?)
         ON CONFLICT(scope, thread_id, report_key) DO UPDATE
           SET attempted_at = excluded.attempted_at
         WHERE discord_review_report_receipts.state = 'pending')SQL");
	statement.bind_all(scope_, thread_id, report_key, attempted_at_ms);
	statement.run();
}

void ReviewReportReceiptRepository::mark_delivered(const std::string& thread_id, const std::string& report_key, const std::optional<std::string>& message_id) {
	const std::lock_guard lock(mutex_);
	insert_delivered(thread_id, report_key, message_id, now_ms_());
}

void ReviewReportReceiptRepository::forget_pending(const std::string& thread_id, const std::string& report_key) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(DELETE FROM discord_review_report_receipts
          WHERE scope = ? AND thread_id = ? AND report_key = ? AND state = 'pending')SQL");
	statement.bind_all(scope_, thread_id, report_key);
	statement.run();
}

ThreadReceiptLedger ReviewReportReceiptRepository::ledger(const std::string& thread_id) {
	ThreadReceiptLedger out;
	out.list = [this, thread_id] { return list(thread_id); };
	out.legacy_imported = [this, thread_id] { return has_imported_legacy_receipts(thread_id); };
	out.import_legacy = [this, thread_id](const std::vector<std::string>& keys) { import_legacy_receipts(thread_id, keys); };
	out.mark_pending = [this, thread_id](const std::string& key, std::int64_t at) { mark_pending(thread_id, key, at); };
	out.mark_delivered = [this, thread_id](const std::string& key, const std::optional<std::string>& id) { mark_delivered(thread_id, key, id); };
	out.forget = [this, thread_id](const std::string& key) { forget_pending(thread_id, key); };
	return out;
}

} // namespace concordia::notify
