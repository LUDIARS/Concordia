// Domain: service-chain
#include "chain/operation_ledger.hpp"

#include <utility>

namespace concordia::chain {

using lapilli::Json;

namespace {

constexpr const char* kCreateRuns = R"SQL(CREATE TABLE IF NOT EXISTS chain_runs (
    id          TEXT    PRIMARY KEY,
    kind        TEXT    NOT NULL,
    input_json  TEXT    NOT NULL,
    started_at  INTEGER NOT NULL,
    closed_at   INTEGER                 -- null = 終わっていない
  ))SQL";
constexpr const char* kCreateOperations = R"SQL(CREATE TABLE IF NOT EXISTS chain_operations (
    kick          TEXT    PRIMARY KEY,
    run           TEXT    NOT NULL REFERENCES chain_runs(id) ON DELETE CASCADE,
    ordinal       INTEGER NOT NULL,     -- call の最後の番号
    step          TEXT    NOT NULL,
    order_json    TEXT    NOT NULL,     -- 送った params (資格は入らない)
    accept_by     INTEGER NOT NULL,
    deadline      INTEGER NOT NULL,
    wait_ms       INTEGER NOT NULL,
    envelope_json TEXT,                 -- 最後に受け取った封筒の写し
    result_json   TEXT,                 -- null = 終わりを見ていない
    created_at    INTEGER NOT NULL,
    updated_at    INTEGER NOT NULL,
    UNIQUE(run, ordinal)
  ))SQL";
constexpr const char* kSelect =
	"SELECT kick, run, ordinal, step, order_json, accept_by, deadline, wait_ms, envelope_json, result_json FROM chain_operations ";

//値を順に渡して 1 回だけ動かす。変えた行数を返す
template <class... Args>
std::int64_t change(lapilli::sqlite::Database& db, const char* sql, const Args&... args) {
	auto statement = db.prepare(sql);
	statement.bind_all(args...);
	return statement.run().changes;
}

std::string call_of(std::int64_t ordinal) { return "1." + std::to_string(ordinal); }
std::int64_t ordinal_of(const std::string& call) { return std::stoll(call.substr(2)); }

} // namespace

void ensure_operation_ledger_schema(lapilli::sqlite::Database& db) {
	db.exec(kCreateRuns);
	db.exec(kCreateOperations);
}

OperationLedger::OperationLedger(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms)
	: db_(std::move(db)), now_ms_(std::move(now_ms)) {}

void OperationLedger::open_run(const std::string& id, const std::string& kind, const Json& input) {
	const std::lock_guard lock(mutex_);
	change(db_, "INSERT INTO chain_runs (id, kind, input_json, started_at) VALUES (?, ?, ?, ?)", id, kind, lapilli::json::stringify(input), now_ms_());
}

void OperationLedger::close_run(const std::string& id) {
	const std::lock_guard lock(mutex_);
	change(db_, "UPDATE chain_runs SET closed_at = ? WHERE id = ? AND closed_at IS NULL", now_ms_(), id);
}

std::vector<excubitor::Work> OperationLedger::open_runs() {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT id, kind, input_json, EXISTS (SELECT 1 FROM chain_operations o WHERE o.run = r.id) "
								 "FROM chain_runs r WHERE closed_at IS NULL ORDER BY started_at, rowid");
	std::vector<excubitor::Work> out;
	while (statement.step()) {
		out.push_back({statement.column_text(0), statement.column_text(1), lapilli::json::parse(statement.column_text(2)), statement.column_int64(3) != 0});
	}
	return out;
}

std::optional<std::string> OperationLedger::kind_of(const std::string& id) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT kind FROM chain_runs WHERE id = ?");
	statement.bind_all(id);
	if (!statement.step()) return std::nullopt;
	return statement.column_text(0);
}

std::string OperationLedger::next_call(const std::string& run) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT COALESCE(MAX(ordinal), 0) + 1 FROM chain_operations WHERE run = ?");
	statement.bind_all(run);
	statement.step();
	return call_of(statement.column_int64(0));
}

void OperationLedger::add(const Operation& operation) {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	change(db_, "INSERT INTO chain_operations (kick, run, ordinal, step, order_json, accept_by, deadline, wait_ms, created_at, updated_at) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
		operation.kick, operation.run, ordinal_of(operation.call), operation.step, lapilli::json::stringify(operation.order), operation.accept_by,
		operation.deadline, operation.wait_ms, now, now);
}

void OperationLedger::save_envelope(const std::string& kick, const Json& envelope) {
	const std::lock_guard lock(mutex_);
	change(db_, "UPDATE chain_operations SET envelope_json = ?, updated_at = ? WHERE kick = ?", lapilli::json::stringify(envelope), now_ms_(), kick);
}

void OperationLedger::finish(const std::string& kick, const Json& result) {
	const std::lock_guard lock(mutex_);
	change(db_, "UPDATE chain_operations SET result_json = ?, updated_at = ? WHERE kick = ?", lapilli::json::stringify(result), now_ms_(), kick);
}

std::optional<OperationLedger::Operation> OperationLedger::latest(const std::string& run, const std::string& step) {
	const std::lock_guard lock(mutex_);
	auto s = db_.prepare(std::string(kSelect) + "WHERE run = ? AND step = ? ORDER BY ordinal DESC LIMIT 1");
	s.bind_all(run, step);
	if (!s.step()) return std::nullopt;
	Operation out;
	out.kick = s.column_text(0);
	out.run = s.column_text(1);
	out.call = call_of(s.column_int64(2));
	out.step = s.column_text(3);
	out.order = lapilli::json::parse(s.column_text(4));
	out.accept_by = s.column_int64(5);
	out.deadline = s.column_int64(6);
	out.wait_ms = s.column_int64(7);
	if (const auto text = s.column_optional<std::string>(8)) out.envelope = lapilli::json::parse(*text);
	if (const auto text = s.column_optional<std::string>(9)) out.result = lapilli::json::parse(*text);
	return out;
}

std::int64_t OperationLedger::sweep() {
	const std::lock_guard lock(mutex_);
	return change(db_, "DELETE FROM chain_runs WHERE closed_at IS NOT NULL AND closed_at < ?", now_ms_() - kRunRetentionMs);
}

} // namespace concordia::chain
