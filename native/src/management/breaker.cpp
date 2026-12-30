// Domain: management
#include "management/breaker.hpp"

namespace concordia::management::breaker {

namespace {

constexpr std::int64_t kTargetWindowMs = 30 * 60000;
constexpr std::int64_t kTriggerWindowMs = 5 * 60000;
constexpr const char* kConfigKeys[] = {"consecutive_failures", "target_oscillation", "concurrency_limit", "trigger_rate_limit", "cooldown_ms"};
const std::vector<std::string> kIntegers = {"id", "epoch", "failures", "consecutive_failures", "target_oscillation", "concurrency_limit", "trigger_rate_limit",
	"cooldown_ms", "opened_at", "target_attempts", "total_attempts"};

Json target_of(const Json& row) {
	if (row.at("project_code").is_null() || row.at("target_key").is_null()) return nullptr;
	return Json{{"project_code", row.at("project_code")}, {"target_key", row.at("target_key")}, {"session_id", row.at("session_id")}};
}

//{project_code, target_key, session_id} の 3 つの値。target が null なら全部 null
std::vector<Json> target_values(const Json& target) {
	if (target.is_null()) return {nullptr, nullptr, nullptr};
	return {target.at("project_code"), target.at("target_key"), target.value("session_id", Json(nullptr))};
}

void insert_event(org::Tx& tx, const char* kind, const Json& target, std::int64_t now, const std::optional<std::string>& run_id = std::nullopt, const Json& reason = nullptr) {
	const auto t = target_values(target);
	tx.exec("INSERT INTO autonomous_loop_breaker_events (epoch,kind,run_id,project_code,target_key,session_id,reason,created_at) "
			"VALUES ((SELECT epoch FROM autonomous_loop_breaker WHERE id=1),?,?,?,?,?,?,?)", {kind, org::or_null(run_id), t[0], t[1], t[2], reason, now});
}

//今の値だけを読む (cooldown を見ない)
Json read(org::Tx& tx) {
	const auto row = tx.first("SELECT * FROM autonomous_loop_breaker WHERE id = 1", {}, kIntegers);
	if (!row) throw std::runtime_error("autonomous_loop_breaker row is missing");
	Json config = Json::object();
	for (const auto* key : kConfigKeys) config[key] = row->at(key);
	return Json{{"status", row->at("opened_at").is_null() ? "CLOSED" : "OPEN"}, {"config", config}, {"consecutive_failures", row->at("failures")}, {"opened_at", row->at("opened_at")},
		{"reason", row->at("reason")}, {"target", target_of(*row)}};
}

void open(org::Tx& tx, const std::string& reason, const Json& target, std::int64_t now) {
	const auto t = target_values(target);
	const auto changed = tx.exec("UPDATE autonomous_loop_breaker SET opened_at=?, reason=?, project_code=?, target_key=?, session_id=? WHERE id=1 AND opened_at IS NULL",
		{now, reason, t[0], t[1], t[2]});
	if (changed == 1) insert_event(tx, "trip", target, now, std::nullopt, reason);
}

std::int64_t count(org::Tx& tx, const std::string& sql) { return tx.first(sql).value().at("n").get<std::int64_t>(); }

//走っている依頼と、始めて結果の来ていない外の走り
std::int64_t active_runs(org::Tx& tx) {
	return count(tx, "SELECT COUNT(*) AS n FROM management_requests WHERE state IN ('launching', 'launch_unknown', 'dispatched')") +
		count(tx, "SELECT COUNT(*) AS n FROM autonomous_loop_breaker_events AS started WHERE started.kind='external_start' AND NOT EXISTS ("
				  "SELECT 1 FROM autonomous_loop_breaker_events AS finished WHERE finished.kind IN ('failure','success') AND finished.run_id=started.run_id)");
}

//上限に当たれば遮断した後の値
Json check_start(org::Tx& tx, const Json& target, std::int64_t now) {
	const auto state = snapshot(tx, now);
	if (state.at("status") == "OPEN") return state;
	const auto counts = tx.first("SELECT COUNT(CASE WHEN created_at > ? AND project_code = ? AND target_key = ? THEN 1 END) AS target_attempts, "
								 "COUNT(CASE WHEN created_at > ? THEN 1 END) AS total_attempts FROM autonomous_loop_breaker_events "
								 "WHERE epoch=(SELECT epoch FROM autonomous_loop_breaker WHERE id=1) AND kind IN ('external_start','managed_start') AND created_at > ? AND created_at <= ?",
		{now - kTargetWindowMs, target.at("project_code"), target.at("target_key"), now - kTriggerWindowMs, now - kTargetWindowMs, now}, kIntegers).value();
	BreakerSignals signals;
	signals.failures = state.at("consecutive_failures").get<std::int64_t>();
	signals.start = {counts.at("target_attempts").get<std::int64_t>() + 1, active_runs(tx), counts.at("total_attempts").get<std::int64_t>() + 1};
	const auto reason = breaker_reason(state.at("config"), signals);
	if (!reason) return state;
	open(tx, *reason, target, now);
	return read(tx);
}

std::optional<Json> start_of(org::Tx& tx, const std::string& run_id) {
	const auto row = tx.first("SELECT project_code,target_key,session_id FROM autonomous_loop_breaker_events WHERE kind='external_start' AND run_id=?", {run_id});
	return row ? std::optional(target_of(*row)) : std::nullopt;
}

std::optional<std::string> result_of(org::Tx& tx, const std::string& run_id) {
	const auto row = tx.first("SELECT kind FROM autonomous_loop_breaker_events WHERE kind IN ('failure','success') AND run_id=?", {run_id});
	return row ? org::text_of(*row, "kind") : std::nullopt;
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	db.exec(R"SQL(
CREATE TABLE IF NOT EXISTS autonomous_loop_breaker (
  id INTEGER PRIMARY KEY CHECK (id = 1), epoch INTEGER NOT NULL DEFAULT 0, failures INTEGER NOT NULL DEFAULT 0,
  consecutive_failures INTEGER NOT NULL DEFAULT 3, target_oscillation INTEGER NOT NULL DEFAULT 3, concurrency_limit INTEGER NOT NULL DEFAULT 5,
  trigger_rate_limit INTEGER NOT NULL DEFAULT 10, cooldown_ms INTEGER, opened_at INTEGER, reason TEXT, project_code TEXT, target_key TEXT, session_id TEXT
);
INSERT OR IGNORE INTO autonomous_loop_breaker (id) VALUES (1);
CREATE TABLE IF NOT EXISTS autonomous_loop_breaker_events (
  id INTEGER PRIMARY KEY, epoch INTEGER NOT NULL, kind TEXT NOT NULL, run_id TEXT, project_code TEXT, target_key TEXT, session_id TEXT, reason TEXT,
  created_at INTEGER NOT NULL, notified_at INTEGER
);
CREATE INDEX IF NOT EXISTS idx_autonomous_loop_breaker_events_window ON autonomous_loop_breaker_events (epoch, kind, created_at);
CREATE UNIQUE INDEX IF NOT EXISTS idx_autonomous_loop_breaker_events_start ON autonomous_loop_breaker_events (run_id) WHERE kind = 'external_start';
CREATE UNIQUE INDEX IF NOT EXISTS idx_autonomous_loop_breaker_events_result ON autonomous_loop_breaker_events (run_id) WHERE kind IN ('failure', 'success') AND run_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_autonomous_loop_breaker_events_alert ON autonomous_loop_breaker_events (id) WHERE kind = 'trip' AND notified_at IS NULL;
)SQL");
}

Json snapshot(org::Tx& tx, std::int64_t now) {
	auto state = read(tx);
	const auto& cooldown = state.at("config").at("cooldown_ms");
	if (state.at("opened_at").is_null() || cooldown.is_null() || now - state.at("opened_at").get<std::int64_t>() < cooldown.get<std::int64_t>()) return state;
	return reset(tx, now);
}

Json trip(org::Tx& tx, const Json& target, std::int64_t now) {
	open(tx, "manual", target, now);
	return read(tx);
}

Json reset(org::Tx& tx, std::int64_t now) {
	tx.exec("UPDATE autonomous_loop_breaker SET opened_at=NULL, reason=NULL, project_code=NULL, target_key=NULL, session_id=NULL, failures=0, epoch=epoch+1 WHERE id=1");
	insert_event(tx, "reset", nullptr, now);
	return read(tx);
}

Json configure(org::Tx& tx, const Json& patch, std::int64_t now) {
	auto config = read(tx).at("config");
	config.update(patch);
	std::vector<Json> values;
	for (const auto* key : kConfigKeys) values.push_back(config.at(key));
	tx.exec("UPDATE autonomous_loop_breaker SET consecutive_failures=?, target_oscillation=?, concurrency_limit=?, trigger_rate_limit=?, cooldown_ms=? WHERE id=1", values);
	return snapshot(tx, now);
}

Json check(org::Tx& tx, const std::string& run_id, const Json& target, std::int64_t now) {
	const auto state = snapshot(tx, now);
	if (state.at("status") == "OPEN") return Json{{"breaker", state}};
	if (const auto known = start_of(tx, run_id)) {
		if (known->is_null() || known->at("project_code") != target.at("project_code") || known->at("target_key") != target.at("target_key")) return Json{{"error", "run_id_conflict"}};
		if (result_of(tx, run_id)) return Json{{"error", "run_already_finished"}};
		return Json{{"breaker", state}};
	}
	auto checked = check_start(tx, target, now);
	if (checked.at("status") == "CLOSED") insert_event(tx, "external_start", target, now, run_id);
	return Json{{"breaker", std::move(checked)}};
}

Json report(org::Tx& tx, const std::string& run_id, const std::string& result, const std::optional<std::string>& session_id, std::int64_t now) {
	auto target = start_of(tx, run_id);
	if (!target || target->is_null()) return Json{{"error", "run_not_found"}};
	const auto prior = result_of(tx, run_id);
	if (prior && *prior != result) return Json{{"error", "run_already_finished"}};
	if (!prior) {
		if (session_id) (*target)["session_id"] = *session_id;
		record_result(tx, result == "success", *target, now, run_id);
		return Json{{"breaker", read(tx)}};
	}
	return Json{{"breaker", snapshot(tx, now)}};
}

bool admit_managed(org::Tx& tx, const Json& target, std::int64_t now, const std::function<bool()>& claim) {
	if (check_start(tx, target, now).at("status") == "OPEN" || !claim()) return false;
	insert_event(tx, "managed_start", target, now);
	return true;
}

void record_result(org::Tx& tx, bool success, const Json& target, std::int64_t now, const std::optional<std::string>& run_id) {
	(void)snapshot(tx, now);
	insert_event(tx, success ? "success" : "failure", target, now, run_id);
	tx.exec(success ? "UPDATE autonomous_loop_breaker SET failures=0 WHERE id=1" : "UPDATE autonomous_loop_breaker SET failures=failures+1 WHERE id=1");
	const auto state = read(tx);
	const auto reason = breaker_reason(state.at("config"), {state.at("consecutive_failures").get<std::int64_t>(), std::nullopt});
	if (reason && state.at("status") == "CLOSED") open(tx, *reason, target, now);
}

std::optional<Alert> next_alert(org::Tx& tx) {
	const auto row = tx.first("SELECT id,reason,project_code,target_key,session_id FROM autonomous_loop_breaker_events WHERE kind='trip' AND notified_at IS NULL ORDER BY id LIMIT 1",
		{}, kIntegers);
	if (!row) return std::nullopt;
	return Alert{row->at("id").get<std::int64_t>(), breaker_alert(row->at("reason").get<std::string>(), target_of(*row))};
}

void mark_alert_delivered(org::Tx& tx, std::int64_t id, std::int64_t now) {
	tx.exec("UPDATE autonomous_loop_breaker_events SET notified_at=? WHERE id=? AND notified_at IS NULL", {now, id});
}

} // namespace concordia::management::breaker
