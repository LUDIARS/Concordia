#include "agent_instructions/repository.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>

namespace concordia::agent_instructions {

using lapilli::sqlite::Statement;

namespace {

//TS 版の移行 150 (agent-instructions)
constexpr const char* kCreate = R"SQL(
CREATE TABLE agent_instructions (
  id             TEXT PRIMARY KEY,
  agent          TEXT NOT NULL,
  type           TEXT NOT NULL,
  title          TEXT NOT NULL,
  body           TEXT NOT NULL,
  params         TEXT NOT NULL DEFAULT '{}',
  status         TEXT NOT NULL CHECK (status IN ('pending', 'acked', 'done', 'failed')),
  created_at     TEXT NOT NULL,
  acked_at       TEXT,
  finished_at    TEXT,
  result_summary TEXT,
  result_detail  TEXT
);
CREATE INDEX idx_agent_instructions_agent_status
  ON agent_instructions(agent, status, created_at);
)SQL";

const std::vector<std::string> kRequired = {"id", "agent", "type", "title", "body", "params", "status", "created_at",
	"acked_at", "finished_at", "result_summary", "result_detail"};

constexpr const char* kColumns =
	"id, agent, type, title, body, params, status, created_at, acked_at, finished_at, result_summary, result_detail";

Instruction read_instruction(const Statement& s) {
	Instruction r;
	r.id = s.column_text(0);
	r.agent = s.column_text(1);
	r.type = s.column_text(2);
	r.title = s.column_text(3);
	r.body = s.column_text(4);
	r.params = s.column_text(5);
	r.status = s.column_text(6);
	r.created_at = s.column_text(7);
	r.acked_at = s.column_optional<std::string>(8);
	r.finished_at = s.column_optional<std::string>(9);
	r.result_summary = s.column_optional<std::string>(10);
	r.result_detail = s.column_optional<std::string>(11);
	return r;
}

std::string select_where(std::string_view where) {
	return std::string("SELECT ") + kColumns + " FROM agent_instructions " + std::string(where);
}

} // namespace

void ensure_instruction_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	const auto columns = db.table_columns("agent_instructions");
	if (columns.empty()) {
		db.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) {
				missing += (missing.empty() ? "" : ", ") + name;
			}
		}
		//古い形の表を勝手に作り直さない (TS 版の移行 150 を先に当てる)
		if (!missing.empty()) {
			throw InstructionSchemaError("agent_instructions lacks columns: " + missing + " (apply the TS migration 150 first)");
		}
	}
	tx.commit();
}

InstructionRepository::InstructionRepository(lapilli::sqlite::Database db, InstructionPorts ports)
	: db_(std::move(db)), ports_(std::move(ports)) {
	// The parent delivery ledger owns retry and expiry for these rows.
	// Opening a second consumer would return its acknowledged work to pending.
	if (!db_.table_columns("cron_agent_deliveries").empty()) {
		throw InstructionSchemaError("instruction delivery already managed by the parent ledger");
	}
}

std::int64_t InstructionRepository::now_ms() const {
	return ports_.now_ms ? ports_.now_ms() : shared::now_ms();
}

std::string InstructionRepository::random_hex(std::size_t bytes) const {
	if (ports_.random_hex) return ports_.random_hex(bytes);
	const std::string raw = lapilli::crypto::random_bytes(bytes);
	static constexpr char hex[] = "0123456789abcdef";
	std::string out;
	out.reserve(bytes * 2);
	for (const char c : raw) {
		const auto b = static_cast<unsigned char>(c);
		out += hex[b >> 4];
		out += hex[b & 0x0F];
	}
	return out;
}

std::optional<Instruction> InstructionRepository::find_locked(const std::string& id) {
	auto stmt = db_.prepare(select_where("WHERE id = ?"));
	stmt.bind_all(id);
	return stmt.first(read_instruction);
}

std::optional<Instruction> InstructionRepository::find(const std::string& id) {
	const std::lock_guard lock(mutex_);
	return find_locked(id);
}

std::optional<Instruction> InstructionRepository::find_by_dedupe_key(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(select_where(
		"WHERE json_valid(params) AND json_extract(params, '$.dedupe_key') = ? ORDER BY created_at ASC, id ASC LIMIT 1"));
	stmt.bind_all(key);
	return stmt.first(read_instruction);
}

RegisterResult InstructionRepository::insert_new_locked(const RegisterInput& input) {
	const auto at = now_ms();
	const auto with_key = with_dedupe_key(input.params, "dk_" + random_hex(16));
	const auto created_at = iso_seconds(at);
	//秒精度 + 24bit 乱数なので衝突はまず無いが、起きたら引き直す (PK 違反で 500 にしない)
	for (int attempt = 0;; ++attempt) {
		const auto id = new_instruction_id(input.agent, at, random_hex(3));
		if (find_locked(id)) {
			if (attempt >= 4) throw std::runtime_error("instruction id collision");
			continue;
		}
		auto stmt = db_.prepare(
			"INSERT INTO agent_instructions (id, agent, type, title, body, params, status, created_at) "
			"VALUES (?, ?, ?, ?, ?, ?, 'pending', ?)");
		stmt.bind_all(id, input.agent, input.type, input.title, input.body, lapilli::json::stringify(with_key.params), created_at);
		stmt.run();
		return {id, "pending", created_at, with_key.dedupe_key};
	}
}

RegisterResult InstructionRepository::register_instruction(const RegisterInput& input) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto result = insert_new_locked(input);
	tx.commit();
	return result;
}

RegisterOnceResult InstructionRepository::register_once(const RegisterInput& input) {
	const auto given = input.params.is_object() ? input.params.find("dedupe_key") : input.params.end();
	if (given == input.params.end() || !given->is_string() || given->get<std::string>().empty()) {
		throw std::invalid_argument("params.dedupe_key is required for register_once");
	}
	const auto key = given->get<std::string>();
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare(select_where(
		"WHERE json_valid(params) AND json_extract(params, '$.dedupe_key') = ? ORDER BY created_at ASC, id ASC LIMIT 1"));
	stmt.bind_all(key);
	if (const auto existing = stmt.first(read_instruction)) {
		tx.commit();
		return {true, existing->id, existing->status};
	}
	auto inserted = insert_new_locked(input);
	tx.commit();
	return {false, inserted.id, std::nullopt};
}

std::int64_t InstructionRepository::requeue_stale_locked(std::int64_t now) {
	auto stmt = db_.prepare(
		"UPDATE agent_instructions SET status = 'pending', acked_at = NULL WHERE status = 'acked' AND acked_at < ?");
	stmt.bind_all(redelivery_cutoff(now));
	return stmt.run().changes;
}

std::int64_t InstructionRepository::requeue_stale() {
	const std::lock_guard lock(mutex_);
	return requeue_stale_locked(now_ms());
}

std::vector<Instruction> InstructionRepository::poll(const std::string& agent, const std::string& status, std::int64_t limit) {
	const std::lock_guard lock(mutex_);
	requeue_stale_locked(now_ms());
	auto stmt = db_.prepare(select_where("WHERE agent = ? AND status = ? ORDER BY created_at ASC, id ASC LIMIT ?"));
	stmt.bind_all(agent, status, limit);
	std::vector<Instruction> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_instruction(s)); });
	return out;
}

AckOutcome InstructionRepository::ack(const std::string& id, const std::string& agent) {
	const std::lock_guard lock(mutex_);
	const auto row = find_locked(id);
	if (!row || row->agent != agent) return {AckOutcome::Kind::not_found, {}, {}};
	switch (decide_ack(row->status)) {
	case AckDecision::conflict:
		return {AckOutcome::Kind::conflict, {}, row->status};
	case AckDecision::duplicate:
		return {AckOutcome::Kind::duplicate, row->acked_at.value_or(""), "acked"};
	case AckDecision::accept:
		break;
	}
	const auto acked_at = iso_seconds(now_ms());
	auto stmt = db_.prepare("UPDATE agent_instructions SET status = 'acked', acked_at = ? WHERE id = ? AND status = 'pending'");
	stmt.bind_all(acked_at, id);
	if (stmt.run().changes == 1) return {AckOutcome::Kind::accepted, acked_at, "acked"};
	//判定の後に別の要求が遷移させた。今の状態で判定し直す (mutex の下では起きないが、別の接続の書き込みに備える)
	const auto fresh = find_locked(id);
	if (!fresh || fresh->agent != agent) return {AckOutcome::Kind::not_found, {}, {}};
	if (fresh->status == "acked") return {AckOutcome::Kind::duplicate, fresh->acked_at.value_or(""), "acked"};
	return {AckOutcome::Kind::conflict, {}, fresh->status};
}

ResultOutcome InstructionRepository::record_result(const std::string& id, const std::string& agent, const std::string& status,
	const std::string& summary, const std::optional<lapilli::Json>& detail) {
	const std::lock_guard lock(mutex_);
	const auto row = find_locked(id);
	if (!row || row->agent != agent) return {ResultOutcome::Kind::not_found, {}, {}};
	const auto stored = stored_summary(summary);
	const std::optional<std::string> detail_text = detail ? std::optional<std::string>(canonical_json(*detail)) : std::nullopt;
	switch (decide_result(row->status, row->result_summary, row->result_detail, status, stored, detail_text)) {
	case ResultDecision::conflict:
		return {ResultOutcome::Kind::conflict, {}, row->status};
	case ResultDecision::duplicate:
		return {ResultOutcome::Kind::duplicate, row->finished_at.value_or(""), status};
	case ResultDecision::accept:
		break;
	}
	const auto finished_at = iso_seconds(now_ms());
	auto stmt = db_.prepare(
		"UPDATE agent_instructions SET status = ?, finished_at = ?, result_summary = ?, result_detail = ?, "
		"acked_at = COALESCE(acked_at, ?) WHERE id = ? AND status IN ('pending', 'acked')");
	stmt.bind_all(status, finished_at, stored, detail_text, finished_at, id);
	if (stmt.run().changes == 1) return {ResultOutcome::Kind::accepted, finished_at, status};
	const auto fresh = find_locked(id);
	if (!fresh || fresh->agent != agent) return {ResultOutcome::Kind::not_found, {}, {}};
	const auto decision = decide_result(fresh->status, fresh->result_summary, fresh->result_detail, status, stored, detail_text);
	if (decision == ResultDecision::duplicate) return {ResultOutcome::Kind::duplicate, fresh->finished_at.value_or(""), status};
	return {ResultOutcome::Kind::conflict, {}, fresh->status};
}

} // namespace concordia::agent_instructions
