// Domain: data-retention
// 保存期間の掃除と DB の手入れ (P7k)。説明は sweep.hpp。
#include "retention/sweep.hpp"

#include <set>

namespace concordia::retention {

namespace {

using lapilli::Json;
using lapilli::sqlite::Database;

constexpr const char* kLastSuccessKey = "retention.last_success_at";

constexpr const char* kErasureLogDdl = R"SQL(CREATE TABLE privacy_erasure_log (
      id          INTEGER PRIMARY KEY AUTOINCREMENT,
      kind        TEXT NOT NULL CHECK (kind IN ('person_erase', 'message_delete')),
      platform    TEXT NOT NULL,
      counts_json TEXT NOT NULL,
      created_at  INTEGER NOT NULL
    ))SQL";
constexpr const char* kErasureLogIndex = "CREATE INDEX idx_privacy_erasure_log_created ON privacy_erasure_log(created_at)";
constexpr const char* kSchemaMetaDdl = R"SQL(CREATE TABLE IF NOT EXISTS schema_meta (
      key TEXT PRIMARY KEY,
      value TEXT NOT NULL
    ))SQL";

void require_columns(Database& db, const char* table, std::initializer_list<const char*> names) {
	const auto columns = db.table_columns(table);
	const std::set<std::string> have(columns.begin(), columns.end());
	for (const auto* name : names) {
		if (!have.contains(name)) throw RetentionSchemaError(std::string(table) + " is missing column " + name);
	}
}

std::int64_t pragma_int(Database& db, const char* sql) {
	auto statement = db.prepare(sql);
	return statement.first([](const lapilli::sqlite::Statement& row) { return row.column_int64(0); }).value_or(0);
}

//TS 版 Number(value) (前後の空白は無視、10 進だけを受ける。小数は切り捨てずにそのまま整数として読めるものだけ)
std::optional<std::int64_t> number_of(const std::string& value) {
	std::size_t begin = 0;
	std::size_t end = value.size();
	while (begin < end && (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\n' || value[begin] == '\r')) ++begin;
	while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\n' || value[end - 1] == '\r')) --end;
	if (begin == end) return 0;	//Number("") は 0
	bool negative = false;
	if (value[begin] == '-' || value[begin] == '+') negative = value[begin++] == '-';
	if (begin == end) return std::nullopt;
	std::int64_t out = 0;
	for (std::size_t i = begin; i < end; ++i) {
		const char c = value[i];
		if (c < '0' || c > '9') return std::nullopt;
		if (out > (INT64_MAX - (c - '0')) / 10) return std::nullopt;
		out = out * 10 + (c - '0');
	}
	return negative ? -out : out;
}

} // namespace

void ensure_privacy_erasure_log_schema(Database& db) {
	if (db.table_columns("privacy_erasure_log").empty()) {
		db.exec(kErasureLogDdl);
		db.exec(kErasureLogIndex);
		return;
	}
	require_columns(db, "privacy_erasure_log", {"id", "kind", "platform", "counts_json", "created_at"});
}

void ensure_schema_meta(Database& db) {
	db.exec(kSchemaMetaDdl);
	require_columns(db, "schema_meta", {"key", "value"});
}

Json sweep_result_json(const RetentionSweepResult& result) {
	Json rows = Json::object();
	for (const auto& [name, step] : result.rows) rows[name] = Json{{"changed", step.changed}, {"truncated", step.truncated}};
	Json errors = Json::array();
	for (const auto& [step, message] : result.errors) errors.push_back(Json{{"step", step}, {"message", message}});
	return Json{{"files", Json::object()}, {"rows", rows}, {"errors", errors}};
}

RetentionSweepResult run_retention_sweep(const RetentionPolicy& policy, std::int64_t now_ms, const std::vector<RetentionDbStep>& steps, std::int64_t chunk,
	std::int64_t max_rows) {
	RetentionSweepResult result;
	for (const auto& step : steps) {
		const auto cutoff = retention_cutoff_ms(now_ms, step.days(policy));
		try {
			RetentionStepResult rows;
			while (true) {
				if (rows.changed >= max_rows) {
					rows.truncated = true;
					break;
				}
				const auto n = step.run(cutoff, chunk);
				rows.changed += n;
				if (n == 0) break;
			}
			result.rows[step.name] = rows;
		} catch (const std::exception& error) {
			result.errors.emplace_back(step.name, error.what());
		}
	}
	return result;
}

std::int64_t delete_expired_erasure_log(Database& db, std::int64_t cutoff_ms, std::int64_t limit) {
	auto statement = db.prepare("DELETE FROM privacy_erasure_log WHERE id IN (SELECT id FROM privacy_erasure_log WHERE created_at < ? LIMIT ?)");
	statement.bind_all(cutoff_ms, limit);
	return static_cast<std::int64_t>(statement.run().changes);
}

std::optional<std::int64_t> read_last_retention_success(Database& db) {
	auto statement = db.prepare("SELECT value FROM schema_meta WHERE key = ?");
	statement.bind_all(std::string(kLastSuccessKey));
	const auto value = statement.first([](const lapilli::sqlite::Statement& row) { return row.column_text(0); });
	if (!value) return std::nullopt;
	return number_of(*value);
}

void record_retention_success(Database& db, std::int64_t now_ms) {
	auto statement = db.prepare("INSERT INTO schema_meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
	statement.bind_all(std::string(kLastSuccessKey), std::to_string(now_ms));
	statement.run();
}

FreePageStats read_free_page_stats(Database& db) {
	FreePageStats stats;
	stats.freelist_pages = pragma_int(db, "PRAGMA freelist_count");
	stats.page_count = pragma_int(db, "PRAGMA page_count");
	stats.free_ratio = stats.page_count > 0 ? static_cast<double>(stats.freelist_pages) / static_cast<double>(stats.page_count) : 0;
	return stats;
}

bool vacuum_recommended(const FreePageStats& stats) { return stats.free_ratio >= kVacuumRecommendFreeRatio; }

WalHealth assess_wal_health(const WalCheckpointResult& result, std::int64_t wal_bytes, std::int64_t limit_bytes) {
	WalHealth health;
	health.pending_frames = std::max<std::int64_t>(0, result.log - result.checkpointed);
	health.starved = result.busy > 0 || health.pending_frames > 0;
	health.oversized = wal_bytes > limit_bytes;
	return health;
}

WalCheckpointResult wal_checkpoint(Database& db, const char* mode) {
	auto statement = db.prepare(std::string("PRAGMA wal_checkpoint(") + mode + ")");
	return statement
		.first([](const lapilli::sqlite::Statement& row) { return WalCheckpointResult{row.column_int64(0), row.column_int64(1), row.column_int64(2)}; })
		.value_or(WalCheckpointResult{});
}

std::int64_t clear_knowledge_search_requests(Database& db, std::int64_t cutoff_ms, std::int64_t limit) {
	if (db.table_columns("knowledge_search_requests").empty()) return 0;
	auto statement = db.prepare("UPDATE knowledge_search_requests SET query = '', trial_context = NULL, user_id = NULL WHERE id IN (SELECT id FROM knowledge_search_requests "
								"WHERE received_at < ? AND (query <> '' OR trial_context IS NOT NULL OR user_id IS NOT NULL) LIMIT ?)");
	statement.bind_all(cutoff_ms / 1000, limit);
	return static_cast<std::int64_t>(statement.run().changes);
}

std::vector<RetentionDbStep> retention_db_steps(Database& db) {
	return {RetentionDbStep{"knowledge-search-requests", [](const RetentionPolicy& p) { return p.human_message_body_days; },
				[&db](std::int64_t cutoff, std::int64_t limit) { return clear_knowledge_search_requests(db, cutoff, limit); }},
		RetentionDbStep{"erasure-log", [](const RetentionPolicy& p) { return p.personal_metadata_days; },
		[&db](std::int64_t cutoff, std::int64_t limit) { return delete_expired_erasure_log(db, cutoff, limit); }}};
}

RetentionSweepResult run_retention_once(const RetentionRunDeps& deps) {
	auto& db = *deps.db;
	const auto result = run_retention_sweep(deps.policy, deps.now_ms(), retention_db_steps(db));
	if (result.errors.empty()) record_retention_success(db, deps.now_ms());
	//消した行の旧いページが WAL に残らないよう切り詰める。読み手が居て切り詰めきれなくても失敗にはしない
	try {
		wal_checkpoint(db, "TRUNCATE");
	} catch (const std::exception& error) {
		if (deps.warn) deps.warn(std::string("wal checkpoint after retention sweep failed: ") + error.what());
	}
	std::string rows;
	std::string truncated;
	for (const auto& [name, step] : result.rows) {
		if (step.changed > 0) rows += (rows.empty() ? "" : ",") + name + "=" + std::to_string(step.changed);
		if (step.truncated) truncated += (truncated.empty() ? "" : ",") + name;
	}
	std::string failed;
	for (const auto& [step, message] : result.errors) failed += (failed.empty() ? "" : ",") + step;
	const auto summary = "rows={" + rows + "} truncated=[" + truncated + "] failed_steps=[" + failed + "]";
	if (!result.errors.empty()) {
		if (deps.warn) deps.warn("retention sweep finished with errors " + summary);
	} else if (deps.info) {
		deps.info("retention sweep finished " + summary);
	}
	return result;
}

} // namespace concordia::retention
