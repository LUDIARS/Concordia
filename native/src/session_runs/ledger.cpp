// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)
#include "session_runs/ledger.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>

#include <algorithm>
#include <concepts>
#include <array>
#include <stdexcept>
#include <utility>

namespace concordia::session_runs {

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kJapanOffsetMs = 9LL * 60 * 60 * 1000;
constexpr std::int64_t kMaxEventsPerRun = 200;	//断られ続けても、記録を増やし続けない
constexpr std::int64_t kShownRuns = 200;
constexpr std::size_t kMinSecret = 32;
constexpr const char* kRestored = "ledger_restored";
constexpr const char* kActive = "('reserved','launching','claimed','running')";

const std::vector<std::string>& integers() {
	static const std::vector<std::string> columns = {"n", "counter", "sequence", "halted", "verified", "blocked", "blocked_until", "enabled", "failures", "issued_day", "launch_by", "claim_by",
		"lease_expires_at", "expires_at", "report_sequence", "observed_at", "health_ok", "remaining", "cancel_requested", "restored", "created_at", "updated_at", "launched_at", "claimed_at",
		"finished_at", "resolved_at", "registered_at", "at", "bytes", "cut", "kept", "acceptance_at"};
	return columns;
}

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).get<std::int64_t>(); }
std::optional<std::int64_t> maybe_number(const Json& row, const char* column) { return row.at(column).is_null() ? std::nullopt : std::optional(number(row, column)); }
Json or_null(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }
Json time_json(const std::optional<std::int64_t>& value) { return value ? Json(shared::format_iso_ms(*value)) : Json(nullptr); }
std::int64_t japan_day(std::int64_t now) { return (now + kJapanOffsetMs) / kDayMs; }

template <class T>
T known(std::optional<T> value, const char* what) {
	if (!value) throw std::runtime_error(std::string("session run ledger: unknown ") + what);
	return *value;
}

Run run_of(const Json& row) {
	Run out;
	out.request_id = text(row, "request_id");
	out.attempt_id = text(row, "attempt_id");
	out.epoch = text(row, "epoch");
	out.request_hash = text(row, "request_hash");
	out.workflow_id = text(row, "workflow_id");
	out.workflow_version = text(row, "workflow_version");
	out.service = text(row, "service");
	out.operation = text(row, "operation");
	out.profile = text(row, "profile");
	out.target = text(row, "target");
	out.kind = known(parse_kind(text(row, "kind")), "kind");
	out.state = known(parse_run_state(text(row, "state")), "state");
	out.reason = org::text_of(row, "reason");
	out.key = known(parse_key_state(text(row, "key_state")), "key state");
	out.launch_by = number(row, "launch_by");
	out.claim_by = maybe_number(row, "claim_by");
	out.lease_expires_at = maybe_number(row, "lease_expires_at");
	out.expires_at = maybe_number(row, "expires_at");
	out.holder_hash = org::text_of(row, "holder_hash");
	out.key_hash = org::text_of(row, "key_hash");
	out.outcome_hash = org::text_of(row, "outcome_hash");
	if (const auto ok = maybe_number(row, "health_ok")) out.last_health_ok = *ok == 1;
	out.cancel_requested = number(row, "cancel_requested") == 1;
	out.resolved = !row.at("resolved_at").is_null();
	out.restored = number(row, "restored") == 1;
	return out;
}

//番号 (attempt_id) は載せない。依頼元には要らない
Json attempt_json(const WorkflowAttempt& value) { return {{"workflowRunId", value.run}, {"nodeId", value.node}, {"attempt", value.attempt}}; }

Json run_json(const Json& row) {
	const auto run = run_of(row);
	Json out{{"requestId", run.request_id}, {"state", name_of(run.state)}, {"reason", org::or_null(run.reason)}, {"kind", name_of(run.kind)},
		{"workflow", Json{{"id", run.workflow_id}, {"version", run.workflow_version}}}, {"service", run.service}, {"operation", run.operation}, {"profile", run.profile}, {"target", run.target},
		{"ledgerEpoch", run.epoch}, {"requestHash", run.request_hash}, {"key", name_of(run.key)}, {"createdAt", time_json(number(row, "created_at"))},
		{"updatedAt", time_json(number(row, "updated_at"))}, {"launchedAt", time_json(maybe_number(row, "launched_at"))}, {"claimedAt", time_json(maybe_number(row, "claimed_at"))},
		{"finishedAt", time_json(maybe_number(row, "finished_at"))}, {"cancelRequested", run.cancel_requested}};
	out["receipt"] = org::text_of(row, "receipt") ? Json{{"result", text(row, "receipt")}, {"remoteId", org::or_null(org::text_of(row, "remote_id"))}} : Json(nullptr);
	out["product"] = org::text_of(row, "product_state") ? Json{{"state", text(row, "product_state")}, {"observedAt", time_json(maybe_number(row, "observed_at"))}} : Json(nullptr);
	out["cleanup"] = org::text_of(row, "cleanup") ? Json{{"state", text(row, "cleanup")}, {"remaining", or_null(maybe_number(row, "remaining"))}} : Json(nullptr);
	//結果を置いた所。中身は確かめていない
	const auto evidence = org::text_of(row, "evidence");
	out["evidence"] = evidence ? lapilli::json::parse(*evidence) : Json(nullptr);
	if (const auto attempt = org::text_of(row, "workflow_attempt")) out["workflowAttempt"] = lapilli::json::parse(*attempt);
	//実行の終わりは、撮影やサービスの検収ではない。検収は人が記録したときだけ合格・不合格になる
	out["acceptance"] = org::text_of(row, "acceptance").value_or("not_checked");
	out["acceptanceDetail"] = org::text_of(row, "acceptance")
		? Json{{"by", text(row, "acceptance_by")}, {"at", time_json(maybe_number(row, "acceptance_at"))}, {"note", org::or_null(org::text_of(row, "acceptance_note"))}}
		: Json(nullptr);
	out["resolution"] = run.resolved ? Json{{"conclusion", text(row, "resolution")}, {"by", text(row, "resolved_by")}, {"at", time_json(maybe_number(row, "resolved_at"))}} : Json(nullptr);
	return out;
}

//答えの文の様子。文そのものは answer_of だけが返す
Json answer_json(org::Tx& tx, const std::string& request_id) {
	const auto row = tx.first("SELECT bytes, cut, problem, text IS NOT NULL AS kept FROM session_run_answers WHERE request_id=?", {request_id});
	if (!row) return nullptr;
	if (const auto problem = org::text_of(*row, "problem")) return Json{{"state", "problem"}, {"problem", *problem}};
	return Json{{"state", number(*row, "kept") == 1 ? "kept" : "expired"}, {"bytes", number(*row, "bytes")}, {"cut", number(*row, "cut") == 1}};
}
Json run_view(org::Tx& tx, const Json& row) {
	auto out = run_json(row);
	out["answer"] = answer_json(tx, text(row, "request_id"));
	return out;
}

struct WorkflowRow {
	Workflow workflow;
	WorkflowState state;
};

Workflow read_version(org::Tx& tx, const std::string& id, const std::string& version) {
	const auto row = tx.first("SELECT definition FROM session_run_workflows WHERE workflow_id=? AND version=?", {id, version});
	if (!row) throw std::runtime_error("session run ledger: a registered workflow version is missing");
	auto parsed = parse_workflow(text(*row, "definition"));
	if (!parsed.value) throw std::runtime_error("session run ledger: a registered workflow cannot be read: " + parsed.error);
	return std::move(*parsed.value);
}

std::optional<WorkflowRow> current_workflow(org::Tx& tx, const std::string& id) {
	const auto row = tx.first("SELECT version, enabled, failures FROM session_run_workflow_state WHERE workflow_id=?", {id});
	if (!row) return std::nullopt;
	return WorkflowRow{read_version(tx, id, text(*row, "version")), {number(*row, "enabled") == 1, number(*row, "failures")}};
}

std::optional<Json> row_by(org::Tx& tx, const char* column, const std::string& value) {
	return tx.first(std::string("SELECT * FROM session_run_requests WHERE ") + column + "=?", {value});
}

bool counts_as_failure(RunState state) { return state == RunState::Failed || state == RunState::Expired || state == RunState::Unknown; }

} // namespace

std::optional<Conclusion> parse_conclusion(std::string_view text) {
	for (const auto each : {Conclusion::Succeeded, Conclusion::Failed, Conclusion::NotStarted}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}

std::string_view name_of(Conclusion value) {
	switch (value) {
	case Conclusion::Succeeded: return "succeeded";
	case Conclusion::Failed: return "failed";
	case Conclusion::NotStarted: return "not_started";
	}
	return "failed";
}

std::optional<Acceptance> parse_acceptance(std::string_view text) {
	if (text == "passed") return Acceptance::Passed;
	if (text == "failed") return Acceptance::Failed;
	return std::nullopt;
}
std::string_view name_of(Acceptance value) { return value == Acceptance::Passed ? "passed" : "failed"; }

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "session_run_ledger",
		"CREATE TABLE session_run_ledger (id INTEGER PRIMARY KEY CHECK (id=1), counter INTEGER NOT NULL, epoch TEXT NOT NULL, sequence INTEGER NOT NULL, halted INTEGER NOT NULL, "
		"halt_reason TEXT NOT NULL, updated_at INTEGER NOT NULL, updated_by TEXT NOT NULL)");
	//前に作られた表には、列だけを足す (起動先の種類が無い行は全部クラウド)
	const auto add = [&db](const char* table, const char* column, const char* type) {
		if (const auto columns = db.table_columns(table); !columns.empty() && std::ranges::find(columns, column) == columns.end()) db.exec(std::string("ALTER TABLE ") + table + " ADD COLUMN " + column + " " + type);
	};
	add("session_run_targets", "provider", "TEXT NOT NULL DEFAULT 'claude-cloud'");
	add("session_run_targets", "relay_worker", "TEXT");
	add("session_run_requests", "evidence", "TEXT");
	add("session_run_requests", "acceptance", "TEXT");
	add("session_run_requests", "acceptance_by", "TEXT");
	add("session_run_requests", "acceptance_at", "INTEGER");
	add("session_run_requests", "acceptance_note", "TEXT");
	org::ensure_table(db, "session_run_targets",
		"CREATE TABLE session_run_targets (id TEXT PRIMARY KEY, provider TEXT NOT NULL DEFAULT 'claude-cloud', environment_id TEXT NOT NULL, launcher_site TEXT NOT NULL, credential_hash TEXT NOT NULL UNIQUE, verified INTEGER NOT NULL, "
		"blocked INTEGER NOT NULL, blocked_until INTEGER, updated_at INTEGER NOT NULL, updated_by TEXT NOT NULL, relay_worker TEXT)");
	org::ensure_table(db, "session_run_workflows",
		"CREATE TABLE session_run_workflows (workflow_id TEXT NOT NULL, version TEXT NOT NULL, definition TEXT NOT NULL, registered_at INTEGER NOT NULL, registered_by TEXT NOT NULL, "
		"PRIMARY KEY (workflow_id, version))");
	org::ensure_table(db, "session_run_workflow_state",
		"CREATE TABLE session_run_workflow_state (workflow_id TEXT PRIMARY KEY, version TEXT NOT NULL, enabled INTEGER NOT NULL, failures INTEGER NOT NULL, updated_at INTEGER NOT NULL, "
		"updated_by TEXT NOT NULL)");
	//試行の番号を足す前に作られた表には、列だけを足す (前の行には番号が無い)
	if (const auto columns = db.table_columns("session_run_requests"); !columns.empty() && std::ranges::find(columns, "workflow_attempt") == columns.end()) {
		db.exec("ALTER TABLE session_run_requests ADD COLUMN workflow_attempt TEXT");
	}
	org::ensure_table(db, "session_run_requests",
		"CREATE TABLE session_run_requests (request_id TEXT PRIMARY KEY, idempotency_key TEXT NOT NULL UNIQUE, attempt_id TEXT NOT NULL UNIQUE, epoch TEXT NOT NULL, request_hash TEXT NOT NULL, "
		"workflow_id TEXT NOT NULL, workflow_version TEXT NOT NULL, service TEXT NOT NULL, operation TEXT NOT NULL, profile TEXT NOT NULL, target TEXT NOT NULL, kind TEXT NOT NULL, input TEXT, "
		"state TEXT NOT NULL, reason TEXT, key_state TEXT NOT NULL, issued_day INTEGER, launch_by INTEGER NOT NULL, claim_by INTEGER, lease_expires_at INTEGER, expires_at INTEGER, "
		"holder_hash TEXT, key_hash TEXT, receipt TEXT, remote_id TEXT, report_sequence INTEGER NOT NULL, product_state TEXT, product TEXT, observed_at INTEGER, health_ok INTEGER, "
		"outcome_hash TEXT, outcome TEXT, cleanup TEXT, remaining INTEGER, cancel_requested INTEGER NOT NULL, restored INTEGER NOT NULL, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, "
		"launched_at INTEGER, claimed_at INTEGER, finished_at INTEGER, resolution TEXT, resolved_by TEXT, resolved_at INTEGER, evidence TEXT, workflow_attempt TEXT, "
		"acceptance TEXT, acceptance_by TEXT, acceptance_at INTEGER, acceptance_note TEXT);"
		"CREATE INDEX idx_session_run_requests_state ON session_run_requests(state, updated_at);"
		"CREATE INDEX idx_session_run_requests_hash ON session_run_requests(request_hash, state);"
		"CREATE INDEX idx_session_run_requests_workflow ON session_run_requests(workflow_id, issued_day)");
	db.exec("CREATE INDEX IF NOT EXISTS idx_session_run_requests_attempt ON session_run_requests(workflow_attempt)");
	org::ensure_table(db, "session_run_answers",
		"CREATE TABLE session_run_answers (request_id TEXT PRIMARY KEY, bytes INTEGER NOT NULL, cut INTEGER NOT NULL, text TEXT, problem TEXT)");
	org::ensure_table(db, "session_run_events",
		"CREATE TABLE session_run_events (id INTEGER PRIMARY KEY AUTOINCREMENT, request_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, detail TEXT NOT NULL);"
		"CREATE INDEX idx_session_run_events_request ON session_run_events(request_id, id)");
}

//1 つの取引の中の仕事
struct Ledger::Turn {
	org::Tx& tx;
	std::int64_t now;
	LedgerMark mark;
	bool halted = false;
	std::string halt_reason;
	std::string by = "cc";
	bool advances = false;	//起動を左右する書き込みをした (通し番号を進める)

	void event(const std::string& request_id, std::string_view kind, std::string_view detail) const {
		tx.exec("INSERT INTO session_run_events (request_id, at, kind, detail) SELECT ?,?,?,? WHERE (SELECT COUNT(*) FROM session_run_events WHERE request_id=?) < ?",
			{request_id, now, std::string(kind), std::string(detail), request_id, kMaxEventsPerRun});
	}
	//判断で変わる欄だけを書く。続けて失敗した数も、状態の変わり目で合わせる
	void save(const Run& run, RunState before) const {
		tx.exec("UPDATE session_run_requests SET state=?, reason=?, key_state=?, claim_by=?, lease_expires_at=?, expires_at=?, holder_hash=?, key_hash=?, outcome_hash=?, health_ok=?, "
				"cancel_requested=?, restored=?, updated_at=? WHERE request_id=?",
			{std::string(name_of(run.state)), org::or_null(run.reason), std::string(name_of(run.key)), or_null(run.claim_by), or_null(run.lease_expires_at), or_null(run.expires_at),
				org::or_null(run.holder_hash), org::or_null(run.key_hash), org::or_null(run.outcome_hash), run.last_health_ok ? Json(*run.last_health_ok ? 1 : 0) : Json(nullptr),
				run.cancel_requested ? 1 : 0, run.restored ? 1 : 0, now, run.request_id});
		if (run.state == before) return;
		event(run.request_id, name_of(run.state), run.reason.value_or(""));
		if (run.state == RunState::Succeeded) tx.exec("UPDATE session_run_workflow_state SET failures=0 WHERE workflow_id=?", {run.workflow_id});
		//台帳を戻したことは、ワークフローの失敗ではない
		else if (counts_as_failure(run.state) && !counts_as_failure(before) && !run.restored) {
			tx.exec("UPDATE session_run_workflow_state SET failures=failures+1 WHERE workflow_id=?", {run.workflow_id});
		}
	}
	//まだ claim されていない鍵を取り消す。起動した後の物まで含めるかは呼ぶ側が決める
	void revoke(const char* column, const std::string& value, bool launched_too, const char* reason) const {
		const std::string states = launched_too ? "('reserved','launching')" : "('reserved')";
		for (const auto& row : tx.query(std::string("SELECT * FROM session_run_requests WHERE ") + column + "=? AND state IN " + states, {value})) {
			auto run = run_of(row);
			const auto before = run.state;
			run.state = RunState::Cancelled;
			run.key = KeyState::Revoked;
			run.reason = reason;
			save(run, before);
		}
	}
	[[nodiscard]] std::optional<TargetState> target(const std::string& id) const {
		const auto row = tx.first("SELECT provider, verified, blocked, blocked_until FROM session_run_targets WHERE id=?", {id});
		if (!row) return std::nullopt;
		const auto until = maybe_number(*row, "blocked_until");
		return TargetState{known(parse_provider(text(*row, "provider")), "target provider"), number(*row, "verified") == 1, number(*row, "blocked") == 1 && (!until || now < *until)};
	}
	[[nodiscard]] std::optional<Denial> occupancy(const Submission& submission, const std::string& hash, const Limits& limits) const {
		const auto count = [&](const std::string& where, const std::vector<Json>& params) {
			return number(*tx.first("SELECT COUNT(*) AS n FROM session_run_requests WHERE " + where, params), "n");
		};
		if (count(std::string("request_hash=? AND state IN ") + kActive, {hash}) > 0) return Denial::SameRequestActive;
		if (count("request_hash=? AND state='unknown' AND resolved_at IS NULL", {hash}) > 0) return Denial::SameRequestUnknown;
		//見えなくなった物も、鍵の期限までは、まだ動いているかもしれない
		const auto running = count(std::string("workflow_id=? AND (state IN ") + kActive + " OR (state='unknown' AND resolved_at IS NULL AND expires_at>?))", {submission.workflow_id, now});
		if (running >= limits.max_concurrent) return Denial::ConcurrencyLimit;
		if (count("workflow_id=? AND issued_day=?", {submission.workflow_id, japan_day(now)}) >= limits.max_per_day) return Denial::DailyLimit;
		return std::nullopt;
	}
};

Ledger::Ledger(lapilli::sqlite::Database db, Options options)
	: store_([&] {
		  ensure_schema(db);
		  return std::move(db);
	  }(), integers()),
	  options_(std::move(options)), file_(options_.epoch_file) {
	if (options_.secret.size() < kMinSecret) throw std::invalid_argument("the session run secret must be at least 32 bytes");
	(void)status();	//控えを使えなければ、ここで止まる
}

void Ledger::restart(Turn& turn, std::int64_t counter, const std::string& by) const {
	turn.mark = next_epoch(counter, lapilli::crypto::to_hex(options_.random_bytes(8)));
	turn.halted = true;
	turn.halt_reason = kRestored;
	turn.by = by;
	turn.advances = true;
	for (const auto& row : turn.tx.query(std::string("SELECT * FROM session_run_requests WHERE state IN ") + kActive)) {
		auto run = run_of(row);
		const auto before = run.state;
		run.state = RunState::Unknown;
		run.reason = kRestored;
		run.restored = true;
		run.key = run.key == KeyState::Bound ? KeyState::Closed : KeyState::Revoked;
		turn.save(run, before);
	}
}

void Ledger::synchronize(Turn& turn, const std::optional<LedgerMark>& outside) const {
	const auto row = turn.tx.first("SELECT * FROM session_run_ledger WHERE id=1");
	if (!row && !outside) {
		turn.mark = next_epoch(0, lapilli::crypto::to_hex(options_.random_bytes(8)));
		turn.advances = true;
		return;
	}
	if (row) {
		turn.mark = {number(*row, "counter"), text(*row, "epoch"), number(*row, "sequence")};
		turn.halted = number(*row, "halted") == 1;
		turn.halt_reason = text(*row, "halt_reason");
		turn.by = text(*row, "updated_by");
	}
	if (row && outside && turn.mark == *outside) return;
	restart(turn, std::max(row ? turn.mark.counter : 0, outside ? outside->counter : 0), "cc");
}

void Ledger::expire_due(Turn& turn) const {
	for (const auto& row : turn.tx.query(std::string("SELECT * FROM session_run_requests WHERE state IN ") + kActive)) {
		auto run = run_of(row);
		const auto before = run.state;
		if (expire(run, turn.now)) turn.save(run, before);
	}
}

void Ledger::remember(Turn& turn) const {
	++turn.mark.sequence;
	turn.tx.exec("INSERT INTO session_run_ledger (id, counter, epoch, sequence, halted, halt_reason, updated_at, updated_by) VALUES (1,?,?,?,?,?,?,?) "
				 "ON CONFLICT(id) DO UPDATE SET counter=excluded.counter, epoch=excluded.epoch, sequence=excluded.sequence, halted=excluded.halted, halt_reason=excluded.halt_reason, "
				 "updated_at=excluded.updated_at, updated_by=excluded.updated_by",
		{turn.mark.counter, turn.mark.epoch, turn.mark.sequence, turn.halted ? 1 : 0, turn.halt_reason, turn.now, turn.by});
	//DB の確定より先に書く。この間で落ちれば、次に開いたときに「戻された」と同じに扱う (止まる側)
	file_.write(turn.mark);
}

//メンバーのテンプレートを外で定義すると MSVC が宣言と結び付けられないので、入れ子の型の中で定義する
struct Ledger::Writing {
	Ledger& ledger;

	template <std::invocable<Turn&> F>
	auto operator()(F&& run) {
		const std::lock_guard lock(ledger.write_mutex_);
		std::optional<LedgerMark> before;
		bool remembered = false;
		try {
			return ledger.store_.write([&](org::Tx& tx) {
				Turn turn{tx, ledger.options_.clock.now_ms(), {}, false, {}};
				before = ledger.file_.read();
				ledger.synchronize(turn, before);
				ledger.expire_due(turn);
				auto result = std::forward<F>(run)(turn);
				if (turn.advances) {
					remembered = true;
					ledger.remember(turn);
				}
				return result;
			});
		} catch (const std::exception&) {
			//DB は元に戻った。控えも戻せなければ、次に開いたときに止まる
			if (remembered && before) {
				try {
					ledger.file_.write(*before);
				} catch (const lapilli::fs::FsError&) {
					throw std::runtime_error("the session run epoch file could not be put back");
				}
			}
			throw;
		}
	}
};

LedgerStatus Ledger::status() {
	return Writing{*this}([](Turn& turn) {
		LedgerStatus out{turn.mark.epoch, turn.halted, turn.halt_reason};
		//既定有効化の条件: 止まっていない・確認済みの起動先がある・有効なワークフローがある・
		//人の片付けを待つ unknown が無い。1 つでも欠ければ、理由を全部返す (合格に寄せない)
		if (turn.halted) out.readiness_reasons.push_back("ledger_halted");
		if (!turn.tx.first("SELECT 1 AS n FROM session_run_targets WHERE verified=1 AND blocked=0 LIMIT 1")) out.readiness_reasons.push_back("no_verified_target");
		if (!turn.tx.first("SELECT 1 AS n FROM session_run_workflow_state WHERE enabled=1 LIMIT 1")) out.readiness_reasons.push_back("no_enabled_workflow");
		if (turn.tx.first("SELECT 1 AS n FROM session_run_requests WHERE state='unknown' AND resolved_at IS NULL LIMIT 1")) out.readiness_reasons.push_back("unresolved_unknown");
		out.ready = out.readiness_reasons.empty();
		return out;
	});
}

// ---- 依頼元 ----

SubmitAnswer Ledger::submit(const Submission& submission) {
	const auto hash = request_hash(submission);
	const auto attempt = submission.workflow_attempt ? Json(lapilli::json::stringify(attempt_json(*submission.workflow_attempt))) : Json(nullptr);
	return Writing{*this}([&](Turn& turn) -> SubmitAnswer {
		using Kind = SubmitAnswer::Kind;
		//戻す前に動いたかもしれないキー。行が無くても受けない
		if (submission.ledger_epoch != turn.mark.epoch) return {Kind::StaleEpoch, {}};
		if (const auto same = row_by(turn.tx, "idempotency_key", submission.idempotency_key)) {
			if (text(*same, "request_hash") != hash || same->at("workflow_attempt") != attempt) return {Kind::Conflict, {}};
			return {Kind::Duplicate, run_view(turn.tx, *same)};
		}
		if (turn.halted) return {Kind::Halted, {}};
		const auto current = current_workflow(turn.tx, submission.workflow_id);
		auto denial = scope_denial(submission, current ? &current->workflow : nullptr, current ? current->state : WorkflowState{});
		const auto* operation = current ? current->workflow.find(submission.service, submission.operation) : nullptr;
		if (!denial) denial = target_denial(turn.target(submission.target), operation);
		if (!denial) denial = turn.occupancy(submission, hash, current->workflow.limits);
		const auto request_id = options_.clock.id("srq_");
		const auto attempt_id = turn.mark.epoch + "." + lapilli::crypto::base64url_encode(options_.random_bytes(32));
		turn.tx.exec("INSERT INTO session_run_requests (request_id, idempotency_key, attempt_id, epoch, request_hash, workflow_id, workflow_version, service, operation, profile, target, kind, input, "
					 "state, reason, key_state, issued_day, launch_by, report_sequence, cancel_requested, restored, created_at, updated_at, workflow_attempt) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,0,0,0,?,?,?)",
			{request_id, submission.idempotency_key, attempt_id, turn.mark.epoch, hash, submission.workflow_id, submission.workflow_version, submission.service, submission.operation,
				submission.profile, submission.target, std::string(name_of(operation ? operation->kind : session_runs::Kind::OneShot)), lapilli::json::stringify(input_json(submission.input)),
				std::string(name_of(denial ? RunState::Denied : RunState::Reserved)), denial ? Json(std::string(name_of(*denial))) : Json(nullptr),
				std::string(name_of(denial ? KeyState::Revoked : KeyState::Issued)), denial ? Json(nullptr) : Json(japan_day(turn.now)), turn.now + kLaunchWithinMs, turn.now, turn.now, attempt});
		turn.event(request_id, denial ? "denied" : "reserved", denial ? std::string(name_of(*denial)) : "registration " + submission.workflow_id + "@" + submission.workflow_version);
		if (!denial) turn.advances = true;
		return {Kind::Recorded, run_view(turn.tx, *row_by(turn.tx, "request_id", request_id))};
	});
}

std::optional<Json> Ledger::find(const std::string& request_id) {
	return Writing{*this}([&](Turn& turn) {
		const auto row = row_by(turn.tx, "request_id", request_id);
		return row ? std::optional(run_view(turn.tx, *row)) : std::nullopt;
	});
}

std::optional<Json> Ledger::answer_of(const std::string& request_id) {
	return store_.read([&](org::Tx& tx) -> std::optional<Json> {
		const auto row = tx.first("SELECT text FROM session_run_answers WHERE request_id=? AND text IS NOT NULL", {request_id});
		if (!row) return std::nullopt;
		auto out = answer_json(tx, request_id);
		out["text"] = text(*row, "text");
		return out;
	});
}

bool Ledger::assigned(const std::string& worker, const WorkflowAttempt& attempt) {
	return Writing{*this}([&](Turn& turn) {
		return turn.tx.first("SELECT 1 AS n FROM session_run_requests r JOIN session_run_targets t ON t.id=r.target WHERE r.workflow_attempt=? AND r.key_hash IS NOT NULL "
							 "AND ((t.provider=? AND t.environment_id=?) OR t.relay_worker=?)",
			{lapilli::json::stringify(attempt_json(attempt)), std::string(name_of(Provider::Worker)), worker, worker}).has_value();
	});
}

Ledger::Cancel Ledger::cancel(const std::string& request_id, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		const auto row = row_by(turn.tx, "request_id", request_id);
		if (!row) return Cancel::NotFound;
		auto run = run_of(*row);
		const auto before = run.state;
		const bool waiting = run.state == RunState::Reserved || run.state == RunState::Launching;
		const bool lost = run.state == RunState::Unknown && !run.resolved && !run.restored;
		if (!waiting && !run.held() && !lost) return Cancel::AlreadyOver;
		turn.advances = true;
		turn.event(request_id, "cancel", by);
		run.cancel_requested = true;
		if (waiting) {
			run.state = RunState::Cancelled;
			run.key = KeyState::Revoked;
			run.reason = "cancelled";
		}
		turn.save(run, before);
		return waiting ? Cancel::Cancelled : Cancel::Requested;
	});
}

// ---- 起動役 ----

std::vector<Json> Ledger::reserved(const std::string& site_id) {
	return Writing{*this}([&](Turn& turn) {
		std::vector<Json> out;
		if (turn.halted) return out;
		for (const auto& row : turn.tx.query("SELECT r.*, t.environment_id AS environment_id, t.provider AS provider FROM session_run_requests r JOIN session_run_targets t ON t.id=r.target "
											 "WHERE r.state='reserved' AND r.epoch=? AND t.launcher_site=? ORDER BY r.created_at, r.request_id",
				 {turn.mark.epoch, site_id})) {
			const auto run = run_of(row);
			out.push_back(Json{{"attemptId", run.attempt_id}, {"ledgerEpoch", run.epoch}, {"workflowId", run.workflow_id}, {"workflowVersion", run.workflow_version}, {"service", run.service},
				{"operation", run.operation}, {"profile", run.profile}, {"target", run.target}, {"provider", text(row, "provider")}, {"environmentId", text(row, "environment_id")},
				{"requestHash", run.request_hash},
				{"launchBy", time_json(run.launch_by)}});
		}
		return out;
	});
}

namespace {

//その拠点に任せた起動先の要求か
bool launches(org::Tx& tx, const std::string& site_id, const Run& run) {
	return tx.first("SELECT 1 AS n FROM session_run_targets WHERE id=? AND launcher_site=?", {run.target, site_id}).has_value();
}

//見つからない番号。古い世代の物なら、そう答える
Refusal missing(const std::string& attempt_id, const std::string& epoch) { return attempt_id.starts_with(epoch + ".") ? Refusal::UnknownAttempt : Refusal::StaleEpoch; }

bool fits(const std::string& value, const std::optional<std::string>& hash) { return hash && lapilli::crypto::constant_time_equal(lapilli::crypto::sha256_hex(value), *hash); }

} // namespace

LaunchAnswer Ledger::launch(const std::string& site_id, const LaunchAsk& ask) {
	return Writing{*this}([&](Turn& turn) -> LaunchAnswer {
		const auto row = row_by(turn.tx, "attempt_id", ask.attempt_id);
		if (!row) return {missing(ask.attempt_id, turn.mark.epoch)};
		auto run = run_of(*row);
		auto refusal = launches(turn.tx, site_id, run) ? launch_refusal(run, ask, turn.mark.epoch, turn.now) : Refusal::NotAllowedHere;
		if (!refusal && turn.halted) refusal = Refusal::LedgerHalted;
		if (refusal) {
			turn.event(run.request_id, "launch_refused", name_of(*refusal));
			return {refusal};
		}
		const auto before = run.state;
		run.state = RunState::Launching;
		run.claim_by = turn.now + kClaimWithinMs;
		turn.save(run, before);
		turn.tx.exec("UPDATE session_run_requests SET launched_at=? WHERE request_id=?", {turn.now, run.request_id});
		turn.advances = true;
		return {std::nullopt, *run.claim_by};
	});
}

std::optional<Refusal> Ledger::receipt(const std::string& site_id, const Receipt& receipt) {
	return Writing{*this}([&](Turn& turn) -> std::optional<Refusal> {
		const auto row = row_by(turn.tx, "attempt_id", receipt.attempt_id);
		if (!row) return missing(receipt.attempt_id, turn.mark.epoch);
		auto run = run_of(*row);
		if (!launches(turn.tx, site_id, run)) return Refusal::NotAllowedHere;
		if (run.epoch != turn.mark.epoch) return Refusal::StaleEpoch;
		if (row->at("launched_at").is_null()) return Refusal::NotLaunched;
		const auto known = org::text_of(*row, "receipt");
		const std::string result(name_of(receipt.result));
		//「分からない」は、後の照会で決まった答えに替えてよい。決まった答えは替えない
		if (known && *known != name_of(ReceiptResult::Unknown)) return *known == result && org::text_of(*row, "remote_id") == receipt.remote_id ? std::nullopt : std::optional(Refusal::AlreadyFinished);
		turn.tx.exec("UPDATE session_run_requests SET receipt=?, remote_id=?, updated_at=? WHERE request_id=?", {result, org::or_null(receipt.remote_id), turn.now, run.request_id});
		turn.event(run.request_id, "receipt", receipt.reason.value_or(result));
		if (receipt.result != ReceiptResult::Refused) return std::nullopt;
		turn.advances = true;
		//作られていないはずのセッションが claim していたら、状態は変えない (記録だけ)
		if (run.state == RunState::Launching) {
			const auto before = run.state;
			run.state = RunState::Failed;
			run.key = KeyState::Revoked;
			run.reason = "launch_refused:" + receipt.reason.value_or("rejected");
			turn.save(run, before);
			turn.tx.exec("UPDATE session_run_requests SET finished_at=? WHERE request_id=?", {turn.now, run.request_id});
		}
		if (receipt.reason == "usage_limit") {
			turn.tx.exec("UPDATE session_run_targets SET blocked=1, blocked_until=?, updated_at=?, updated_by=? WHERE id=?", {or_null(receipt.blocked_until), turn.now, site_id, run.target});
			turn.revoke("target", run.target, false, "usage_limit");
		}
		return std::nullopt;
	});
}

// ---- ランナー ----

std::optional<std::string> Ledger::launcher_site_of(const std::string& credential) {
	const auto hash = lapilli::crypto::sha256_hex(credential);
	return store_.read([&](org::Tx& tx) -> std::optional<std::string> {
		const auto row = tx.first("SELECT launcher_site FROM session_run_targets WHERE credential_hash=?", {hash});
		return row ? org::text_of(*row, "launcher_site") : std::nullopt;
	});
}

ClaimAnswer Ledger::claim(const std::string& credential, const ClaimAsk& ask) {
	const auto credential_hash = lapilli::crypto::sha256_hex(credential);
	const auto nonce_hash = lapilli::crypto::sha256_hex(ask.nonce);
	return Writing{*this}([&](Turn& turn) -> ClaimAnswer {
		const auto target = turn.tx.first("SELECT id FROM session_run_targets WHERE credential_hash=?", {credential_hash});
		if (!target) return {};
		ClaimAnswer out;
		out.authorized = true;
		const auto row = row_by(turn.tx, "attempt_id", ask.attempt_id);
		if (!row) {
			out.refusal = missing(ask.attempt_id, turn.mark.epoch);
			return out;
		}
		auto run = run_of(*row);
		const auto refuse = [&](Refusal refusal) {
			turn.event(run.request_id, "claim_refused", name_of(refusal));
			out.refusal = refusal;
			return out;
		};
		if (run.target != text(*target, "id")) return refuse(Refusal::NotAllowedHere);
		const auto workflow = read_version(turn.tx, run.workflow_id, run.workflow_version);
		const auto* operation = workflow.find(run.service, run.operation);
		if (!operation) throw std::runtime_error("session run ledger: a registered operation is missing");
		const auto decision = decide_claim(run, ask, nonce_hash, operation->requirements, turn.mark.epoch, turn.now);
		if (decision.refusal) return refuse(*decision.refusal);
		if (turn.halted) return refuse(Refusal::LedgerHalted);
		auto key = derive_key(options_.secret, run.attempt_id, run.epoch, ask.nonce);
		if (decision.repeated) {
			if (!fits(key, run.key_hash)) return refuse(Refusal::KeyUnavailable);
		} else {
			const auto before = run.state;
			run.state = RunState::Claimed;
			run.key = KeyState::Bound;
			run.holder_hash = nonce_hash;
			run.key_hash = lapilli::crypto::sha256_hex(key);
			run.expires_at = turn.now + operation->time_limit_ms + operation->cleanup_ms;
			run.lease_expires_at = std::min(turn.now + kRunLeaseMs, *run.expires_at);
			turn.save(run, before);
			turn.tx.exec("UPDATE session_run_requests SET claimed_at=? WHERE request_id=?", {turn.now, run.request_id});
			turn.advances = true;
		}
		out.key = std::move(key);
		out.lease_expires_at = *run.lease_expires_at;
		out.expires_at = *run.expires_at;
		Json requirements = Json::object();
		for (const auto& [name, value] : operation->requirements) requirements[name] = value;
		const auto attempt = org::text_of(*row, "workflow_attempt");
		out.work = Json{{"requestId", run.request_id}, {"workflow", Json{{"id", run.workflow_id}, {"version", run.workflow_version}}}, {"kind", name_of(run.kind)}, {"service", run.service},
			{"operation", run.operation}, {"profile", run.profile}, {"target", run.target}, {"input", lapilli::json::parse(text(*row, "input"))}, {"requires", std::move(requirements)},
			{"requestHash", run.request_hash}, {"timeLimitMs", operation->time_limit_ms}, {"cleanupMs", operation->cleanup_ms},
			{"workflowAttempt", attempt ? lapilli::json::parse(*attempt) : Json(nullptr)}};
		return out;
	});
}

ReportAnswer Ledger::report(const std::string& key, const Report& report) {
	return Writing{*this}([&](Turn& turn) -> ReportAnswer {
		const auto row = row_by(turn.tx, "attempt_id", report.attempt_id);
		if (!row) return {};
		auto run = run_of(*row);
		if (!fits(key, run.key_hash)) {
			turn.event(run.request_id, "report_refused", "wrong_key");
			return {};
		}
		ReportAnswer out;
		out.authorized = true;
		if ((out.refusal = report_refusal(run, report, turn.mark.epoch, turn.now))) {
			turn.event(run.request_id, "report_refused", name_of(*out.refusal));
			return out;
		}
		const auto before = run.state;
		run.lease_expires_at = std::min(turn.now + kRunLeaseMs, *run.expires_at);
		//見失っていた持ち主が戻った。渡し直していないので、続けてよい
		if (run.state == RunState::Unknown) run.reason.reset();
		const bool started = row->at("product_state").is_string() && !row->at("product").is_null();
		const bool newer = report.sequence > number(*row, "report_sequence");
		run.state = started || (newer && report.pid) ? RunState::Running : RunState::Claimed;
		if (newer) {
			if (report.health) run.last_health_ok = report.health->ok;
			//PID は一度見えたら残す (終わった後の報告で消さない)
			const auto product = report.pid ? Json(lapilli::json::stringify(Json{{"pid", *report.pid}, {"startedAt", time_json(report.started_at)}})) : row->at("product");
			turn.tx.exec("UPDATE session_run_requests SET report_sequence=?, product_state=?, product=?, observed_at=? WHERE request_id=?",
				{report.sequence, std::string(name_of(observed_product(run, report))), product, report.observed_at, run.request_id});
		}
		turn.save(run, before);
		out.lease_expires_at = *run.lease_expires_at;
		out.cancel = run.cancel_requested;
		return out;
	});
}

FinishAnswer Ledger::finish(const std::string& key, const Finish& finish) { return finish_as({.key = &key}, finish); }
FinishAnswer Ledger::finish_by_worker(const std::string& worker, const Finish& finish) { return finish_as({.worker = &worker}, finish); }

FinishAnswer Ledger::finish_as(const Bearer& bearer, const Finish& finish) {
	const auto hash = finish_hash(finish);
	return Writing{*this}([&](Turn& turn) -> FinishAnswer {
		const auto row = row_by(turn.tx, "attempt_id", finish.attempt_id);
		if (!row) return {};
		auto run = run_of(*row);
		//ワーカーは、自分の環境の起動先か、取り次ぐと人が登録したクラウドの起動先で、実行権を渡し終えた試行だけ
		const bool allowed = bearer.key != nullptr
			? fits(*bearer.key, run.key_hash)
			: run.key_hash && turn.tx.first("SELECT 1 AS n FROM session_run_targets WHERE id=? AND ((provider=? AND environment_id=?) OR relay_worker=?)", {run.target, std::string(name_of(Provider::Worker)), *bearer.worker, *bearer.worker});
		if (!allowed) {
			turn.event(run.request_id, "finish_refused", bearer.key != nullptr ? "wrong_key" : "wrong_worker");
			return {};
		}
		if (bearer.worker != nullptr) turn.event(run.request_id, "finish_by_worker", *bearer.worker);
		FinishAnswer out;
		out.authorized = true;
		out.state = run.state;
		const auto decision = decide_finish(run, hash, turn.mark.epoch);
		out.duplicate = decision.duplicate;
		out.refusal = decision.refusal;
		if (decision.refusal) {
			//人が照合に使えるように、名乗った結果も残す
			turn.event(run.request_id, "finish_refused", std::string(name_of(*decision.refusal)) + " " + std::string(name_of(finish.outcome)) + " cleanup=" + std::string(name_of(finish.cleanup)));
			return out;
		}
		if (decision.duplicate) return out;
		const auto before = run.state;
		const auto settled = settle(run, finish);
		run.state = settled.state;
		run.reason = settled.reason;
		run.key = KeyState::Closed;
		run.outcome_hash = hash;
		turn.save(run, before);
		turn.tx.exec("UPDATE session_run_requests SET outcome=?, cleanup=?, remaining=?, finished_at=?, product_state=?, evidence=? WHERE request_id=?",
			{std::string(name_of(finish.outcome)), std::string(name_of(finish.cleanup)), or_null(finish.remaining), turn.now,
				finish.cleanup == Cleanup::Clean ? Json(std::string(name_of(ProductState::Exited))) : row->at("product_state"),
				finish.evidence ? Json(lapilli::json::stringify(*finish.evidence)) : Json(nullptr), run.request_id});
		if (finish.answer) {
			turn.tx.exec("INSERT INTO session_run_answers (request_id, bytes, cut, text, problem) VALUES (?,?,?,?,?)",
				{run.request_id, finish.answer->bytes, finish.answer->cut ? 1 : 0, org::or_null(finish.answer->text), org::or_null(finish.answer->problem)});
		}
		turn.advances = true;
		out.state = run.state;
		return out;
	});
}

// ---- 人 ----

std::string Ledger::register_target(const TargetForm& form, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		auto credential = lapilli::crypto::base64url_encode(options_.random_bytes(32));
		//作り直しは、前の資格と確認の印を無効にする
		turn.revoke("target", form.id, true, "target_changed");
		turn.tx.exec("INSERT INTO session_run_targets (id, provider, environment_id, launcher_site, credential_hash, verified, blocked, updated_at, updated_by, relay_worker) VALUES (?,?,?,?,?,0,0,?,?,?) "
					 "ON CONFLICT(id) DO UPDATE SET provider=excluded.provider, environment_id=excluded.environment_id, launcher_site=excluded.launcher_site, credential_hash=excluded.credential_hash, verified=0, blocked=0, "
					 "blocked_until=NULL, updated_at=excluded.updated_at, updated_by=excluded.updated_by, relay_worker=excluded.relay_worker",
			{form.id, std::string(name_of(form.provider)), form.environment_id, form.launcher_site, lapilli::crypto::sha256_hex(credential), turn.now, by, org::or_null(form.relay_worker)});
		turn.advances = true;
		return credential;
	});
}

bool Ledger::set_target_verified(const std::string& id, bool verified, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		const auto changed = turn.tx.exec("UPDATE session_run_targets SET verified=?, blocked=0, blocked_until=NULL, updated_at=?, updated_by=? WHERE id=?", {verified ? 1 : 0, turn.now, by, id});
		if (changed == 0) return false;
		if (!verified) turn.revoke("target", id, true, "target_not_verified");
		turn.advances = true;
		return true;
	});
}

bool Ledger::register_workflow(const std::string& definition, const Workflow& workflow, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		const auto known = turn.tx.first("SELECT definition FROM session_run_workflows WHERE workflow_id=? AND version=?", {workflow.id, workflow.version});
		if (known && text(*known, "definition") != definition) return false;
		if (!known) {
			turn.tx.exec("INSERT INTO session_run_workflows (workflow_id, version, definition, registered_at, registered_by) VALUES (?,?,?,?,?)", {workflow.id, workflow.version, definition, turn.now, by});
		}
		//前の版に縛った鍵は、もう登録と合わない
		if (turn.tx.first("SELECT 1 AS n FROM session_run_workflow_state WHERE workflow_id=? AND version<>?", {workflow.id, workflow.version})) {
			turn.revoke("workflow_id", workflow.id, true, "workflow_version_changed");
		}
		//止めてあるワークフローは、新しい版を登録しても止まったまま
		turn.tx.exec("INSERT INTO session_run_workflow_state (workflow_id, version, enabled, failures, updated_at, updated_by) VALUES (?,?,1,0,?,?) "
					 "ON CONFLICT(workflow_id) DO UPDATE SET version=excluded.version, failures=0, updated_at=excluded.updated_at, updated_by=excluded.updated_by",
			{workflow.id, workflow.version, turn.now, by});
		turn.advances = true;
		return true;
	});
}

bool Ledger::set_workflow_enabled(const std::string& id, bool enabled, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		if (turn.tx.exec("UPDATE session_run_workflow_state SET enabled=?, failures=0, updated_at=?, updated_by=? WHERE workflow_id=?", {enabled ? 1 : 0, turn.now, by, id}) == 0) return false;
		turn.advances = true;
		if (enabled) return true;
		turn.revoke("workflow_id", id, true, "workflow_disabled");
		turn.tx.exec("UPDATE session_run_requests SET cancel_requested=1, updated_at=? WHERE workflow_id=? AND state IN ('claimed','running')", {turn.now, id});
		return true;
	});
}

Ledger::Resolve Ledger::resolve(const std::string& request_id, Conclusion conclusion, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		const auto row = row_by(turn.tx, "request_id", request_id);
		if (!row) return Resolve::NotFound;
		const auto run = run_of(*row);
		if (run.state != RunState::Unknown || run.resolved) return Resolve::NotUnknown;
		turn.tx.exec("UPDATE session_run_requests SET resolution=?, resolved_by=?, resolved_at=?, key_state=?, updated_at=? WHERE request_id=?",
			{std::string(name_of(conclusion)), by, turn.now, std::string(name_of(run.key == KeyState::Revoked ? KeyState::Revoked : KeyState::Closed)), turn.now, request_id});
		turn.event(request_id, "resolved", name_of(conclusion));
		turn.advances = true;
		return Resolve::Resolved;
	});
}

Ledger::Accept Ledger::record_acceptance(const std::string& request_id, Acceptance verdict, const std::string& note, const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		const auto row = row_by(turn.tx, "request_id", request_id);
		if (!row) return Accept::NotFound;
		const auto run = run_of(*row);
		const bool finished = run.state == RunState::Succeeded || run.state == RunState::Failed || run.state == RunState::Cancelled ||
			run.state == RunState::Expired || run.state == RunState::Denied || (run.state == RunState::Unknown && run.resolved);
		if (!finished) return Accept::NotFinished;
		turn.tx.exec("UPDATE session_run_requests SET acceptance=?, acceptance_by=?, acceptance_at=?, acceptance_note=?, updated_at=? WHERE request_id=?",
			{std::string(name_of(verdict)), by, turn.now, note.empty() ? Json(nullptr) : Json(note), turn.now, request_id});
		turn.event(request_id, "acceptance", name_of(verdict));
		return Accept::Recorded;
	});
}

LedgerStatus Ledger::declare_restored(const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		restart(turn, turn.mark.counter, by);
		return LedgerStatus{turn.mark.epoch, turn.halted, turn.halt_reason};
	});
}

bool Ledger::resume(const std::string& by) {
	return Writing{*this}([&](Turn& turn) {
		if (!turn.halted) return true;
		if (turn.tx.first("SELECT 1 AS n FROM session_run_requests WHERE state='unknown' AND restored=1 AND resolved_at IS NULL LIMIT 1")) return false;
		turn.halted = false;
		turn.halt_reason.clear();
		turn.by = by;
		turn.advances = true;
		return true;
	});
}

Json Ledger::admin_view() {
	return Writing{*this}([&](Turn& turn) {
		Json targets = Json::array();
		for (const auto& row : turn.tx.query("SELECT * FROM session_run_targets ORDER BY id")) {
			targets.push_back(Json{{"id", text(row, "id")}, {"provider", text(row, "provider")}, {"environmentId", text(row, "environment_id")}, {"launcherSite", text(row, "launcher_site")}, {"relayWorker", org::or_null(org::text_of(row, "relay_worker"))},
				{"verified", number(row, "verified") == 1}, {"usageLimited", turn.target(text(row, "id"))->blocked}, {"usageLimitedUntil", time_json(maybe_number(row, "blocked_until"))},
				{"updatedAt", time_json(number(row, "updated_at"))}, {"updatedBy", text(row, "updated_by")}});
		}
		Json workflows = Json::array();
		for (const auto& row : turn.tx.query("SELECT s.workflow_id AS workflow_id, s.version AS version, s.enabled AS enabled, s.failures AS failures, s.updated_at AS updated_at, "
											 "s.updated_by AS updated_by, w.definition AS definition FROM session_run_workflow_state s "
											 "JOIN session_run_workflows w ON w.workflow_id=s.workflow_id AND w.version=s.version ORDER BY s.workflow_id")) {
			const auto issued = turn.tx.first("SELECT COUNT(*) AS n FROM session_run_requests WHERE workflow_id=? AND issued_day=?", {text(row, "workflow_id"), japan_day(turn.now)});
			workflows.push_back(Json{{"id", text(row, "workflow_id")}, {"version", text(row, "version")}, {"enabled", number(row, "enabled") == 1}, {"consecutiveFailures", number(row, "failures")},
				{"issuedToday", number(*issued, "n")}, {"definition", lapilli::json::parse(text(row, "definition"))}, {"updatedAt", time_json(number(row, "updated_at"))},
				{"updatedBy", text(row, "updated_by")}});
		}
		Json runs = Json::array();
		for (const auto& row : turn.tx.query("SELECT * FROM session_run_requests ORDER BY created_at DESC, request_id LIMIT ?", {kShownRuns})) {
			auto run = run_view(turn.tx, row);
			Json events = Json::array();
			for (const auto& event : turn.tx.query("SELECT at, kind, detail FROM session_run_events WHERE request_id=? ORDER BY id DESC LIMIT 20", {text(row, "request_id")})) {
				events.push_back(Json{{"at", time_json(number(event, "at"))}, {"kind", text(event, "kind")}, {"detail", text(event, "detail")}});
			}
			run["events"] = std::move(events);
			runs.push_back(std::move(run));
		}
		Json reasons = Json::array();
		if (turn.halted) reasons.push_back("ledger_halted");
		if (!turn.tx.first("SELECT 1 AS n FROM session_run_targets WHERE verified=1 AND blocked=0 LIMIT 1")) reasons.push_back("no_verified_target");
		if (!turn.tx.first("SELECT 1 AS n FROM session_run_workflow_state WHERE enabled=1 LIMIT 1")) reasons.push_back("no_enabled_workflow");
		if (turn.tx.first("SELECT 1 AS n FROM session_run_requests WHERE state='unknown' AND resolved_at IS NULL LIMIT 1")) reasons.push_back("unresolved_unknown");
		return Json{{"ledger", Json{{"ledgerEpoch", turn.mark.epoch}, {"halted", turn.halted}, {"haltReason", turn.halted ? Json(turn.halt_reason) : Json(nullptr)},
						{"ready", reasons.empty()}, {"readinessReasons", reasons}}},
			{"targets", std::move(targets)},
			{"workflows", std::move(workflows)}, {"runs", std::move(runs)}};
	});
}

void Ledger::sweep() {
	(void)Writing{*this}([](Turn& turn) {
		const auto old = turn.now - kKeepDetailMs;
		//まだ人が片付けていない unknown の記録は残す。キー・ハッシュ・結論は、どれも消さない
		const std::string over = std::string("state NOT IN ") + kActive + " AND NOT (state='unknown' AND resolved_at IS NULL) AND updated_at<?";
		turn.tx.exec("DELETE FROM session_run_events WHERE request_id IN (SELECT request_id FROM session_run_requests WHERE " + over + ")", {old});
		turn.tx.exec("UPDATE session_run_answers SET text=NULL WHERE text IS NOT NULL AND request_id IN (SELECT request_id FROM session_run_requests WHERE " + over + ")", {old});
		return turn.tx.exec("UPDATE session_run_requests SET input=NULL, product=NULL WHERE input IS NOT NULL AND " + over, {old});
	});
}

} // namespace concordia::session_runs
