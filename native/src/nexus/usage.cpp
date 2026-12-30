// Domain: nexus-intake
#include "nexus/usage.hpp"

#include "shared/iso_time.hpp"

#include <cmath>
#include <set>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 256 * 1024;
constexpr std::size_t kMaxRuns = 200;
constexpr std::int64_t kJstOffsetMs = 9LL * 60 * 60 * 1000;
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr double kMicroUsd = 1'000'000;

constexpr const char* kRunsDdl = R"(CREATE TABLE nexus_run_usage (
	site_id TEXT NOT NULL, source TEXT NOT NULL CHECK (source IN ('nexus', 'task')), run_id TEXT NOT NULL, revision INTEGER NOT NULL, assignment_id TEXT, project_key TEXT,
	provider TEXT NOT NULL, model TEXT, contract TEXT NOT NULL CHECK (contract IN ('subscription', 'org-key')), outcome TEXT NOT NULL, started_at INTEGER, used_at INTEGER NOT NULL,
	input_tokens INTEGER, output_tokens INTEGER, cache_read_tokens INTEGER, cache_creation_tokens INTEGER, cost_micro_usd INTEGER, received_at INTEGER NOT NULL,
	PRIMARY KEY (site_id, source, run_id)
);
CREATE INDEX idx_nexus_run_usage_used ON nexus_run_usage(used_at);
CREATE INDEX idx_nexus_run_usage_assignment ON nexus_run_usage(site_id, assignment_id))";
constexpr const char* kSitesDdl = "CREATE TABLE nexus_usage_reports (site_id TEXT PRIMARY KEY, last_report_at INTEGER NOT NULL)";

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> kColumns = {"revision", "used_at", "input_tokens", "output_tokens", "cache_read_tokens", "cache_creation_tokens", "cost_micro_usd", "last_report_at",
		"day", "runs", "unknown_runs", "tokens"};
	return kColumns;
}

RunUsage read_run(const Json& value, const std::string& path, std::int64_t now_ms) {
	body::strict(value, path, {"runId", "revision", "assignmentId", "projectKey", "provider", "model", "contract", "outcome", "startedAt", "usedAt", "inputTokens", "outputTokens",
		"cacheReadTokens", "cacheCreationTokens", "costUsd"});
	RunUsage run;
	run.run_id = body::token(value, path, "runId", 200);
	run.revision = body::count(value, path, "revision", 9'007'199'254'740'991);
	run.assignment_id = body::optional_token(value, path, "assignmentId", 200);
	run.project_key = body::optional_text(value, path, "projectKey", 1, 100);
	if (run.project_key && run.project_key->find_first_of("\n\t") != std::string::npos) body::fail(path + ".projectKey: must be one line");
	run.provider = body::token(value, path, "provider", 40);
	run.model = body::optional_token(value, path, "model", 100);
	run.contract = body::one_of(value, path, "contract", {"subscription", "org-key"});
	run.outcome = body::one_of(value, path, "outcome", {"running", "done", "failed", "declined", "unknown"});
	body::iso_time(value, path, "usedAt", &run.used_at);
	if (run.used_at < 0 || run.used_at > now_ms + kFutureSlackMs) body::fail(path + ".usedAt: out of range");
	if (value.contains("startedAt")) {
		std::int64_t started = 0;
		body::iso_time(value, path, "startedAt", &started);
		if (started < 0 || started > run.used_at) body::fail(path + ".startedAt: must not be after usedAt");
		run.started_at = started;
	}
	run.input_tokens = body::count(value, path, "inputTokens", kMaxRunTokens);
	run.output_tokens = body::count(value, path, "outputTokens", kMaxRunTokens);
	run.cache_read_tokens = body::optional_count(value, path, "cacheReadTokens", kMaxRunTokens);
	run.cache_creation_tokens = body::optional_count(value, path, "cacheCreationTokens", kMaxRunTokens);
	if (const auto cost = value.find("costUsd"); cost != value.end()) {
		//個人契約は定額で、仕事ごとの金額は無い
		if (run.contract != "org-key") body::fail(path + ".costUsd: only for org-key runs");
		if (!cost->is_number()) body::fail(path + ".costUsd: expected number");
		const auto usd = cost->get<double>();
		if (!(usd >= 0 && usd <= static_cast<double>(kMaxRunUsd))) body::fail(path + ".costUsd: out of range");
		run.cost_micro_usd = static_cast<std::int64_t>(std::llround(usd * kMicroUsd));
	}
	return run;
}

Json number(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }
std::optional<std::int64_t> optional_number(const Json& row, const char* column) {
	const auto& value = row.at(column);
	return value.is_null() ? std::nullopt : std::optional(value.get<std::int64_t>());
}
std::int64_t integer(const Json& row, const char* column) { return optional_number(row, column).value_or(0); }

void write_run(org::Tx& tx, const std::string& site_id, const char* source, const RunUsage& run, std::int64_t now_ms) {
	tx.exec("INSERT INTO nexus_run_usage (site_id, source, run_id, revision, assignment_id, project_key, provider, model, contract, outcome, started_at, used_at, input_tokens, output_tokens, "
			"cache_read_tokens, cache_creation_tokens, cost_micro_usd, received_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
			"ON CONFLICT(site_id, source, run_id) DO UPDATE SET revision = excluded.revision, assignment_id = excluded.assignment_id, project_key = excluded.project_key, "
			"provider = excluded.provider, model = excluded.model, contract = excluded.contract, outcome = excluded.outcome, started_at = excluded.started_at, used_at = excluded.used_at, "
			"input_tokens = excluded.input_tokens, output_tokens = excluded.output_tokens, cache_read_tokens = excluded.cache_read_tokens, "
			"cache_creation_tokens = excluded.cache_creation_tokens, cost_micro_usd = excluded.cost_micro_usd, received_at = excluded.received_at",
		{site_id, source, run.run_id, run.revision, org::or_null(run.assignment_id), org::or_null(run.project_key), run.provider, org::or_null(run.model), run.contract, run.outcome,
			number(run.started_at), run.used_at, number(run.input_tokens), number(run.output_tokens), number(run.cache_read_tokens), number(run.cache_creation_tokens),
			number(run.cost_micro_usd), now_ms});
}

std::vector<UsagePoint> points_of(const std::vector<Json>& rows) {
	std::vector<UsagePoint> out;
	out.reserve(rows.size());
	for (const auto& row : rows) {
		out.push_back({row.at("site_id").get<std::string>(), row.at("run_id").get<std::string>(), row.at("provider").get<std::string>(), integer(row, "used_at"), integer(row, "tokens")});
	}
	return out;
}

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "nexus_run_usage", kRunsDdl);
	org::ensure_table(db, "nexus_usage_reports", kSitesDdl);
	return db;
}

} // namespace

Parsed<UsageReport> parse_usage_report(std::string_view text, std::int64_t now_ms) {
	try {
		const Json root = body::parse(text, kMaxBody);
		body::strict(root, "body", {"schemaVersion", "runs"});
		body::schema_version(root, "body");
		const std::string top = "body";	//参照を返す関数へ一時の文字列を渡さない (GCC の警告)
		const Json& items = body::array(root, top, "runs", kMaxRuns);
		UsageReport report;
		std::set<std::string> seen;
		for (std::size_t i = 0; i < items.size(); ++i) {
			const std::string path = "body.runs[" + std::to_string(i) + "]";
			auto run = read_run(items[i], path, now_ms);
			if (!seen.insert(run.run_id).second) body::fail(path + ".runId: duplicated");
			report.runs.push_back(std::move(run));
		}
		return {std::move(report), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

std::int64_t jst_day(std::int64_t at_ms) {
	const std::int64_t shifted = at_ms + kJstOffsetMs;
	return shifted >= 0 ? shifted / kDayMs : (shifted - kDayMs + 1) / kDayMs;
}
std::string jst_date(std::int64_t day) { return shared::format_iso_ms(day * kDayMs).substr(0, 10); }
//1970-01-01 (0 日目) は木曜
std::int64_t jst_week_start(std::int64_t day) { return day - (((day + 3) % 7) + 7) % 7; }
std::int64_t jst_day_start_ms(std::int64_t day) { return day * kDayMs - kJstOffsetMs; }

UsageSum& UsageSum::operator+=(const UsageSum& other) {
	runs += other.runs;
	unknown_runs += other.unknown_runs;
	input_tokens += other.input_tokens;
	output_tokens += other.output_tokens;
	const auto add = [](std::optional<std::int64_t>& to, const std::optional<std::int64_t>& value) {
		if (value) to = to.value_or(0) + *value;
	};
	add(cache_read_tokens, other.cache_read_tokens);
	add(cache_creation_tokens, other.cache_creation_tokens);
	add(cost_micro_usd, other.cost_micro_usd);
	return *this;
}

UsageStore::UsageStore(lapilli::sqlite::Database db) : store_(with_schema(std::move(db)), integer_columns()) {}

UsageStore::ApplyResult UsageStore::apply(const std::string& site_id, const UsageReport& report, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		ApplyResult result;
		for (const auto& run : report.runs) {
			const auto current = tx.first("SELECT revision FROM nexus_run_usage WHERE site_id = ? AND source = 'nexus' AND run_id = ?", {site_id, run.run_id});
			if (current && integer(*current, "revision") >= run.revision) {
				//数の変わらない長い走行も「動いている」と見せるため、同じ revision なら受けた時刻だけ新しくする
				if (run.outcome == "running" && integer(*current, "revision") == run.revision) {
					tx.exec("UPDATE nexus_run_usage SET received_at = ? WHERE site_id = ? AND source = 'nexus' AND run_id = ? AND outcome = 'running'", {now_ms, site_id, run.run_id});
				}
				++result.ignored;
				continue;
			}
			write_run(tx, site_id, "nexus", run, now_ms);
			//同じ割り当てを、結果と報告の両方で数えない
			if (run.assignment_id) tx.exec("DELETE FROM nexus_run_usage WHERE site_id = ? AND source = 'task' AND run_id = ?", {site_id, *run.assignment_id});
			++result.accepted;
		}
		tx.exec("INSERT INTO nexus_usage_reports (site_id, last_report_at) VALUES (?, ?) ON CONFLICT(site_id) DO UPDATE SET last_report_at = MAX(last_report_at, excluded.last_report_at)",
			{site_id, now_ms});
		return result;
	});
}

bool UsageStore::record_task(const federation::FinishedAssignment& task, std::int64_t now_ms) {
	if (task.outcome == federation::TaskOutcome::Declined && !task.usage) return false;
	RunUsage run;
	run.run_id = task.assignment_id;
	run.assignment_id = task.assignment_id;
	if (!task.project.empty()) run.project_key = task.project;
	run.provider = task.provider;
	run.contract = std::string(federation::name_of(task.contract));
	run.outcome = std::string(federation::name_of(task.outcome));
	run.used_at = now_ms;
	//ありえない大きさの値は、足さずに「分からない」と残す
	if (task.usage && task.usage->input_tokens <= kMaxRunTokens && task.usage->output_tokens <= kMaxRunTokens) {
		run.input_tokens = task.usage->input_tokens;
		run.output_tokens = task.usage->output_tokens;
	}
	return store_.write([&](org::Tx& tx) {
		if (tx.first("SELECT 1 AS runs FROM nexus_run_usage WHERE site_id = ? AND assignment_id = ? LIMIT 1", {task.runner_id, task.assignment_id})) return false;
		write_run(tx, task.runner_id, "task", run, now_ms);
		return true;
	});
}

std::vector<UsageRow> UsageStore::rows(std::int64_t from_ms, std::int64_t until_ms) {
	const auto found = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT (used_at + ?) / ? AS day, site_id, project_key, contract, provider, COUNT(*) AS runs, SUM(input_tokens IS NULL) AS unknown_runs, "
						"SUM(input_tokens) AS input_tokens, SUM(output_tokens) AS output_tokens, SUM(cache_read_tokens) AS cache_read_tokens, "
						"SUM(cache_creation_tokens) AS cache_creation_tokens, SUM(cost_micro_usd) AS cost_micro_usd FROM nexus_run_usage "
						"WHERE used_at >= ? AND used_at < ? GROUP BY day, site_id, project_key, contract, provider ORDER BY day, site_id, project_key, contract, provider",
			{kJstOffsetMs, kDayMs, from_ms, until_ms});
	});
	std::vector<UsageRow> out;
	out.reserve(found.size());
	for (const auto& row : found) {
		out.push_back({integer(row, "day"), row.at("site_id").get<std::string>(), org::text_of(row, "project_key"), row.at("contract").get<std::string>(), row.at("provider").get<std::string>(),
			{integer(row, "runs"), integer(row, "unknown_runs"), integer(row, "input_tokens"), integer(row, "output_tokens"), optional_number(row, "cache_read_tokens"),
				optional_number(row, "cache_creation_tokens"), optional_number(row, "cost_micro_usd")}});
	}
	return out;
}

std::vector<UsagePoint> UsageStore::points(std::int64_t since_ms) {
	return points_of(store_.read([&](org::Tx& tx) {
		return tx.query("SELECT site_id, run_id, provider, used_at, input_tokens + output_tokens AS tokens FROM nexus_run_usage WHERE used_at >= ? AND input_tokens IS NOT NULL "
						"ORDER BY used_at, site_id, run_id", {since_ms});
	}));
}

std::vector<UsagePoint> UsageStore::running(std::int64_t received_since_ms) {
	return points_of(store_.read([&](org::Tx& tx) {
		return tx.query("SELECT site_id, run_id, provider, used_at, input_tokens + output_tokens AS tokens FROM nexus_run_usage WHERE outcome = 'running' AND received_at >= ? "
						"ORDER BY used_at DESC, site_id, run_id LIMIT 500", {received_since_ms});
	}));
}

std::map<std::string, std::int64_t> UsageStore::last_reports() {
	std::map<std::string, std::int64_t> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT site_id, last_report_at FROM nexus_usage_reports"); })) {
		out[row.at("site_id").get<std::string>()] = integer(row, "last_report_at");
	}
	return out;
}

std::optional<UsageSum> UsageStore::self_usage(std::int64_t from_day, std::int64_t to_day) {
	return store_.read([&](org::Tx& tx) -> std::optional<UsageSum> {
		if (!tx.has_table("org_budget_ledger")) return std::nullopt;
		const auto row = tx.first("SELECT COUNT(*) AS runs, SUM(estimated = 1 AND input_tokens + output_tokens = 0) AS unknown_runs, SUM(input_tokens) AS input_tokens, SUM(output_tokens) AS output_tokens, SUM(cache_read_tokens) AS cache_read_tokens, "
								  "SUM(cache_write_5m_tokens + cache_write_1h_tokens) AS cache_creation_tokens, SUM(micro_usd) AS cost_micro_usd FROM org_budget_ledger "
								  "WHERE subject_tier = 'self' AND day_key >= ? AND day_key <= ?", {jst_date(from_day), jst_date(to_day)});
		return UsageSum{integer(*row, "runs"), integer(*row, "unknown_runs"), integer(*row, "input_tokens"), integer(*row, "output_tokens"), optional_number(*row, "cache_read_tokens"),
			optional_number(*row, "cache_creation_tokens"), optional_number(*row, "cost_micro_usd")};
	});
}

} // namespace concordia::nexus
