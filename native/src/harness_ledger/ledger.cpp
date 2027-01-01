// Domain: harness-ledger
// @spec 開発ツールの判定の記録を残す台帳
#include "harness_ledger/ledger.hpp"

#include "harness_events/batch.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace concordia::harness_ledger {

namespace {

using session_runs::CallAnswer;

const std::vector<std::string>& integers() {
	static const std::vector<std::string> columns = {"id", "attempt", "acked", "last_sequence", "created_at", "received_at", "attempt_ref", "sequence", "from_seq", "to_seq", "at", "n", "rank", "warned"};
	return columns;
}
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }
std::string text(const Json& row, const char* column) { return row.at(column).get<std::string>(); }

AttemptKey key_of(const Json& body) {
	return {text(body, "orgId"), text(body, "environmentId"), text(body, "workerId"), text(body, "workflowRunId"), text(body, "nodeId"), number(body, "attempt")};
}

//1 つの取引の中の仕事
struct Receiving {
	org::Tx& tx;
	std::int64_t now;
	const AttemptKey& key;
	std::int64_t ref = 0;
	std::int64_t acked = 0;
	Json last_sequence{};

	void open() {
		const std::vector<Json> which{key.org_id, key.environment_id, key.worker_id, key.workflow_run_id, key.node_id, key.attempt};
		auto values = which;
		values.insert(values.end(), {now, now});
		tx.exec("INSERT INTO harness_attempts (org_id, environment_id, worker_id, workflow_run_id, node_id, attempt, acked, created_at, received_at) VALUES (?,?,?,?,?,?,0,?,?) "
				"ON CONFLICT(org_id, environment_id, worker_id, workflow_run_id, node_id, attempt) DO UPDATE SET received_at=excluded.received_at",
			values);
		const auto row = tx.first("SELECT id, acked, last_sequence FROM harness_attempts WHERE org_id=? AND environment_id=? AND worker_id=? AND workflow_run_id=? AND node_id=? AND attempt=?", which).value();
		ref = number(row, "id");
		acked = number(row, "acked");
		last_sequence = row.at("last_sequence");
	}
	//先に受けた物を残し、違ったことだけを書く。送り直しでは増えない
	void conflict(const char* kind, std::int64_t sequence, const std::string& event_id = {}) const {
		tx.exec("INSERT INTO harness_conflicts (attempt_ref, kind, sequence, event_id, at) VALUES (?,?,?,?,?) ON CONFLICT DO NOTHING", {ref, kind, sequence, event_id, now});
	}
	void gap(std::int64_t from, std::int64_t to, const std::string& reason) const {
		tx.exec("INSERT INTO harness_gaps (attempt_ref, from_seq, to_seq, reason, received_at) VALUES (?,?,?,?,?) ON CONFLICT DO NOTHING", {ref, from, to, reason, now});
	}

	void event(const Json& one) const {
		const auto id = text(one, "eventId");
		const auto sequence = number(one, "sequence");
		const auto digest = lapilli::crypto::sha256_hex(one.dump());
		if (const auto known = tx.first("SELECT attempt_ref, sequence, digest FROM harness_events WHERE org_id=? AND environment_id=? AND worker_id=? AND event_id=?", {key.org_id, key.environment_id, key.worker_id, id})) {
			const bool here = number(*known, "attempt_ref") == ref && number(*known, "sequence") == sequence;
			if (here && text(*known, "digest") == digest) return;
			conflict(here ? "content_changed" : "id_reused", sequence, id);
			//この番号には何も置けない。空いたままだと後ろの番号を答えられず、送る側が止まる
			if (!here) gap(sequence, sequence, "conflict");
			return;
		}
		if (tx.first("SELECT 1 AS n FROM harness_events WHERE attempt_ref=? AND sequence=?", {ref, sequence})) return conflict("sequence_taken", sequence, id);
		tx.exec("INSERT INTO harness_events (attempt_ref, sequence, org_id, environment_id, worker_id, event_id, evaluation_id, rule_id, observed_at, severity, decision, summary, evidence_ref, digest, received_at) "
				"VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
			{ref, sequence, key.org_id, key.environment_id, key.worker_id, id, one.at("evaluationId"), one.at("ruleId"), one.at("observedAt"), one.at("severity"), one.at("decision"), one.at("summary"),
				one.at("evidenceRef"), digest, now});
	}
	void close(std::int64_t last) {
		if (last_sequence.is_null()) last_sequence = last;
		else if (last_sequence != Json(last)) conflict("last_sequence_changed", last);
	}
	//続けて受けた最後の番号。送れないと言われた番号は、受けたのと同じに進める (欠けたことは harness_gaps に残る)
	void advance() {
		while (true) {
			if (tx.first("SELECT 1 AS n FROM harness_events WHERE attempt_ref=? AND sequence=?", {ref, acked + 1})) {
				++acked;
				continue;
			}
			const auto to = number(tx.first("SELECT MAX(to_seq) AS to_seq FROM harness_gaps WHERE attempt_ref=? AND from_seq<=?", {ref, acked + 1}).value(), "to_seq");
			if (to <= acked) return;
			acked = to;
		}
	}
	[[nodiscard]] std::int64_t highest() const {
		return std::max(number(tx.first("SELECT MAX(sequence) AS sequence FROM harness_events WHERE attempt_ref=?", {ref}).value(), "sequence"),
			number(tx.first("SELECT MAX(to_seq) AS to_seq FROM harness_gaps WHERE attempt_ref=?", {ref}).value(), "to_seq"));
	}

	Json run(const harness_events::Batch& batch) {
		open();
		if (batch.kind == "events") {
			for (const auto& one : batch.body.at("events")) event(one);
		} else if (batch.kind == "gap") {
			gap(number(batch.body, "from"), number(batch.body, "to"), text(batch.body, "reason"));
		} else {
			close(number(batch.body, "lastSequence"));
		}
		if (!last_sequence.is_null() && highest() > last_sequence.get<std::int64_t>()) conflict("after_last", last_sequence.get<std::int64_t>());
		advance();
		tx.exec("UPDATE harness_attempts SET acked=?, last_sequence=? WHERE id=?", {acked, last_sequence, ref});
		return Json{{"acked", acked}, {"conflicts", number(tx.first("SELECT COUNT(*) AS n FROM harness_conflicts WHERE attempt_ref=?", {ref}).value(), "n")}};
	}
};

//欠けたと分かっている番号があるか。後から届いた物は数えない
bool lost(org::Tx& tx, std::int64_t ref) {
	std::int64_t to = 0;
	for (const auto& gap : tx.query("SELECT from_seq, to_seq FROM harness_gaps WHERE attempt_ref=? ORDER BY from_seq, to_seq", {ref})) {
		const auto from = std::max(number(gap, "from_seq"), to + 1);
		to = std::max(to, number(gap, "to_seq"));
		if (from > to) continue;
		if (number(tx.first("SELECT COUNT(*) AS n FROM harness_events WHERE attempt_ref=? AND sequence BETWEEN ? AND ?", {ref, from, to}).value(), "n") != to - from + 1) return true;
	}
	return false;
}

//同じ判定で当たった規則は 1 回と数える。警告と阻止が一緒なら阻止とし、警告があったことも残す
Json evaluations(org::Tx& tx, std::int64_t ref) {
	std::int64_t counts[3] = {0, 0, 0};
	std::int64_t denied_with_warning = 0;
	for (const auto& row : tx.query("SELECT rank, warned, COUNT(*) AS n FROM (SELECT MAX(CASE decision WHEN 'deny' THEN 2 WHEN 'warn' THEN 1 ELSE 0 END) AS rank, MAX(severity='warning') AS warned "
									"FROM harness_events WHERE attempt_ref=? GROUP BY evaluation_id) GROUP BY rank, warned",
			 {ref})) {
		const auto rank = number(row, "rank");
		counts[rank] += number(row, "n");
		if (rank == 2 && number(row, "warned") == 1) denied_with_warning += number(row, "n");
	}
	return Json{{"allow", counts[0]}, {"warn", counts[1]}, {"deny", counts[2]}, {"deniedWithWarning", denied_with_warning}};
}

Json attempt_json(org::Tx& tx, const Json& row, const std::function<bool(const AttemptKey&)>& ended) {
	const AttemptKey key{text(row, "org_id"), text(row, "environment_id"), text(row, "worker_id"), text(row, "workflow_run_id"), text(row, "node_id"), number(row, "attempt")};
	const auto ref = number(row, "id");
	const auto acked = number(row, "acked");
	const auto& last = row.at("last_sequence");
	Json reasons = Json::array();
	if (tx.first("SELECT 1 AS n FROM harness_events WHERE attempt_ref=? AND sequence>? UNION ALL SELECT 1 AS n FROM harness_gaps WHERE attempt_ref=? AND from_seq>?", {ref, acked, ref, acked})) reasons.push_back("waiting_for_earlier");
	if (lost(tx, ref)) reasons.push_back("lost");
	if (tx.first("SELECT 1 AS n FROM harness_conflicts WHERE attempt_ref=?", {ref})) reasons.push_back("conflict");
	if (!last.is_null() && acked < last.get<std::int64_t>()) reasons.push_back("tail_missing");
	if (last.is_null() && ended && ended(key)) reasons.push_back("not_closed");
	const char* collection = !reasons.empty() ? "unknown" : last.is_null() ? "collecting" : "complete";
	return Json{{"orgId", key.org_id}, {"environmentId", key.environment_id}, {"workerId", key.worker_id}, {"workflowRunId", key.workflow_run_id}, {"nodeId", key.node_id}, {"attempt", key.attempt}, {"acked", acked},
		{"lastSequence", last}, {"collection", collection}, {"reasons", std::move(reasons)}, {"evaluations", evaluations(tx, ref)}, {"receivedAt", shared::format_iso_ms(number(row, "received_at"))}};
}

std::int64_t page(std::int64_t limit) { return std::clamp<std::int64_t>(limit, 1, 500); }

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	ensure_schema(db);
	return db;
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "harness_attempts",
		"CREATE TABLE harness_attempts (id INTEGER PRIMARY KEY AUTOINCREMENT, org_id TEXT NOT NULL, environment_id TEXT NOT NULL, worker_id TEXT NOT NULL, workflow_run_id TEXT NOT NULL, node_id TEXT NOT NULL, "
		"attempt INTEGER NOT NULL, acked INTEGER NOT NULL, last_sequence INTEGER, created_at INTEGER NOT NULL, received_at INTEGER NOT NULL, "
		"UNIQUE (org_id, environment_id, worker_id, workflow_run_id, node_id, attempt));"
		"CREATE INDEX idx_harness_attempts_run ON harness_attempts(workflow_run_id);"
		"CREATE INDEX idx_harness_attempts_received ON harness_attempts(received_at)");
	org::ensure_table(db, "harness_events",
		"CREATE TABLE harness_events (attempt_ref INTEGER NOT NULL, sequence INTEGER NOT NULL, org_id TEXT NOT NULL, environment_id TEXT NOT NULL, worker_id TEXT NOT NULL, event_id TEXT NOT NULL, "
		"evaluation_id TEXT NOT NULL, rule_id TEXT, observed_at TEXT NOT NULL, severity TEXT NOT NULL, decision TEXT NOT NULL, summary TEXT NOT NULL, evidence_ref TEXT, digest TEXT NOT NULL, "
		"received_at INTEGER NOT NULL, PRIMARY KEY (attempt_ref, sequence), UNIQUE (org_id, environment_id, worker_id, event_id));"
		"CREATE INDEX idx_harness_events_evaluation ON harness_events(attempt_ref, evaluation_id)");
	org::ensure_table(db, "harness_gaps",
		"CREATE TABLE harness_gaps (attempt_ref INTEGER NOT NULL, from_seq INTEGER NOT NULL, to_seq INTEGER NOT NULL, reason TEXT NOT NULL, received_at INTEGER NOT NULL, PRIMARY KEY (attempt_ref, from_seq, to_seq))");
	org::ensure_table(db, "harness_conflicts",
		"CREATE TABLE harness_conflicts (attempt_ref INTEGER NOT NULL, kind TEXT NOT NULL, sequence INTEGER NOT NULL, event_id TEXT NOT NULL, at INTEGER NOT NULL, PRIMARY KEY (attempt_ref, kind, sequence, event_id))");
}

Ledger::Ledger(lapilli::sqlite::Database db, Ports ports) : ports_(std::move(ports)), store_(with_schema(std::move(db)), integers()) {
	if (!ports_.assigned || !ports_.now_ms) throw std::invalid_argument("harness ledger: needs a way to check assignments");
}

CallAnswer Ledger::take(const std::string& worker, const std::string& text) {
	const auto batch = harness_events::parse_batch(text);
	if (!batch.value) return {400, Json{{"error", "invalid_body"}, {"detail", batch.error}}};
	const auto key = key_of(batch.value->body);
	if (key.worker_id != worker) return session_runs::error_answer(403, "wrong_worker");
	if (!ports_.assigned(key)) return session_runs::error_answer(403, "not_assigned");
	return {200, store_.write([&](org::Tx& tx) { return Receiving{.tx = tx, .now = ports_.now_ms(), .key = key}.run(*batch.value); })};
}

Json Ledger::attempts(const AttemptsQuery& query) {
	std::string where = "1=1";
	std::vector<Json> params;
	for (const auto& [column, value] : {std::pair{"workflow_run_id", &query.workflow_run_id}, std::pair{"worker_id", &query.worker_id}}) {
		if (!*value) continue;
		where += std::string(" AND ") + column + "=?";
		params.emplace_back(**value);
	}
	params.emplace_back(page(query.limit));
	return store_.read([&](org::Tx& tx) {
		Json out = Json::array();
		for (const auto& row : tx.query("SELECT * FROM harness_attempts WHERE " + where + " ORDER BY received_at DESC, id DESC LIMIT ?", params)) out.push_back(attempt_json(tx, row, query.ended));
		return out;
	});
}

Json Ledger::events(const EventsQuery& query) {
	std::string where = "a.workflow_run_id=?";
	std::vector<Json> params{query.workflow_run_id};
	const auto add = [&](const char* column, const auto& value) {
		if (!value) return;
		where += std::string(" AND ") + column + "=?";
		params.emplace_back(*value);
	};
	add("a.node_id", query.node_id);
	add("a.attempt", query.attempt);
	add("e.rule_id", query.rule_id);
	add("e.severity", query.severity);
	add("e.decision", query.decision);
	params.insert(params.end(), {page(query.limit), std::max<std::int64_t>(query.offset, 0)});
	return store_.read([&](org::Tx& tx) {
		Json out = Json::array();
		for (const auto& row : tx.query("SELECT e.*, a.node_id AS node_id, a.attempt AS attempt, a.acked AS acked FROM harness_events e JOIN harness_attempts a ON a.id=e.attempt_ref WHERE " + where +
					 " ORDER BY e.attempt_ref, e.sequence LIMIT ? OFFSET ?",
				 params)) {
			out.push_back(Json{{"environmentId", row.at("environment_id")}, {"workerId", row.at("worker_id")}, {"nodeId", row.at("node_id")}, {"attempt", row.at("attempt")}, {"sequence", row.at("sequence")},
				{"eventId", row.at("event_id")}, {"evaluationId", row.at("evaluation_id")}, {"ruleId", row.at("rule_id")}, {"observedAt", row.at("observed_at")}, {"severity", row.at("severity")},
				{"decision", row.at("decision")}, {"summary", row.at("summary")}, {"evidenceRef", row.at("evidence_ref")}, {"held", number(row, "sequence") > number(row, "acked")},
				{"receivedAt", shared::format_iso_ms(number(row, "received_at"))}});
		}
		return out;
	});
}

} // namespace concordia::harness_ledger
