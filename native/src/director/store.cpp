// Domain: director-patrol
// Director の表。説明は store.hpp。
#include "director/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::director {

namespace {

//TS 版の移行 (56・57・63・64・65・68・69・87) を通した後の形
constexpr const char* kCases = R"SQL(
CREATE TABLE director_cases (
  id          TEXT PRIMARY KEY,
  title       TEXT NOT NULL,
  goal        TEXT NOT NULL,
  project     TEXT NOT NULL,
  created_at  INTEGER NOT NULL,
  updated_at  INTEGER NOT NULL,
  session_id  TEXT,
  team_id     TEXT,
  stall_ticks INTEGER NOT NULL DEFAULT 0,
  status_card_channel_id TEXT,
  status_card_message_id TEXT
);
CREATE INDEX idx_director_cases_session ON director_cases(session_id, updated_at DESC);
)SQL";
constexpr const char* kSteps = R"SQL(
CREATE TABLE director_steps (
  id                  TEXT PRIMARY KEY,
  case_id             TEXT NOT NULL,
  sequence            INTEGER NOT NULL,
  kind                TEXT NOT NULL,
  title               TEXT NOT NULL,
  status              TEXT NOT NULL,
  task_path           TEXT,
  delegation_run_id   TEXT,
  local_pr_id         TEXT,
  confirm_run_id      TEXT,
  handoff_note        TEXT,
  created_at          INTEGER NOT NULL,
  updated_at          INTEGER NOT NULL,
  UNIQUE(case_id, sequence)
);
)SQL";
constexpr const char* kDecisions = R"SQL(
CREATE TABLE director_decisions (
  audit_sequence    INTEGER PRIMARY KEY AUTOINCREMENT,
  id                TEXT NOT NULL UNIQUE,
  case_id           TEXT NOT NULL,
  step_id           TEXT NOT NULL,
  kind              TEXT NOT NULL,
  question          TEXT NOT NULL,
  facts_json        TEXT NOT NULL,
  options_json      TEXT NOT NULL,
  impact            TEXT NOT NULL,
  decision          TEXT NOT NULL,
  instruction       TEXT NOT NULL,
  genius_available  INTEGER NOT NULL,
  genius_cards_json TEXT NOT NULL,
  created_at        INTEGER NOT NULL,
  plan_version      INTEGER,
  plan_md_ref       TEXT,
  pending_question_id INTEGER,
  human_answer      TEXT,
  human_answered_at INTEGER
);
CREATE INDEX idx_director_decisions_case_sequence ON director_decisions(case_id, audit_sequence ASC);
CREATE INDEX idx_director_decisions_step_sequence ON director_decisions(step_id, audit_sequence ASC);
CREATE INDEX idx_director_decisions_pending_question ON director_decisions(pending_question_id);
)SQL";

const std::string kCaseColumns = "id, title, goal, project, session_id, team_id, created_at, updated_at";
const std::string kStepColumns = "id, case_id, sequence, kind, title, status, task_path, delegation_run_id, local_pr_id, confirm_run_id, handoff_note, created_at, updated_at";

//巡回が残した引き継ぎの文から、公開してよい分類だけを作る
const std::string kRunNote =
	"WHEN s.delegation_run_id IS NOT NULL AND s.handoff_note = 'delegation run ' || s.delegation_run_id || ' not found' THEN 'run-missing' "
	"WHEN s.delegation_run_id IS NOT NULL AND s.handoff_note IN ('delegation run ' || s.delegation_run_id || ' failed', "
	"'delegation run ' || s.delegation_run_id || ' spawn_failed') THEN 'run-failed' ";

std::vector<Json> values_of(const Json& row, const std::string& columns) {
	std::vector<Json> out;
	for (const auto& column : lapilli::text::split(columns, ',')) out.push_back(row.at(lapilli::text::js_trim(column)));
	return out;
}
std::string marks(std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += i == 0 ? "?" : ", ?";
	return out;
}
void insert(org::Tx& tx, const std::string& table, const std::string& columns, const Json& row) {
	const auto values = values_of(row, columns);
	tx.exec("INSERT INTO " + table + "(" + columns + ") VALUES (" + marks(values.size()) + ")", values);
}
void touch(org::Tx& tx, const Json& case_id, const Json& at) { tx.exec("UPDATE director_cases SET updated_at = MAX(updated_at, ?) WHERE id = ?", {at, case_id}); }

Json string_array(const Json& stored) {
	Json out = Json::array();
	const auto parsed = lapilli::json::try_parse(stored.get<std::string>());
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (item.is_string()) out.push_back(item);
	}
	return out;
}

//Genius のカード。1 枚でも形が違えば空にする
Json cards(const Json& stored) {
	const auto parsed = lapilli::json::try_parse(stored.get<std::string>());
	if (!parsed || !parsed->is_array()) return Json::array();
	Json out = Json::array();
	for (const auto& row : *parsed) {
		const auto text = [&row](const char* key) { return row.contains(key) && row.at(key).is_string() && !lapilli::text::js_trim(row.at(key).get<std::string>()).empty(); };
		if (!row.is_object() || !text("id") || !text("title") || !row.contains("score") || !row.at("score").is_number()) return Json::array();
		Json card{{"id", row.at("id")}, {"title", row.at("title")}, {"score", row.at("score")}};
		for (const char* key : {"domain", "category", "situation", "judgment", "rationale", "confidence", "tags"}) {
			if (!row.contains(key)) continue;
			const auto& value = row.at(key);
			const std::string_view name(key);
			const bool valid = name == "confidence" ? value.is_number()
				: name == "tags"					? value.is_array() && std::all_of(value.begin(), value.end(), [](const Json& tag) { return tag.is_string(); })
													: value.is_string() || (name == "category" && value.is_null());
			if (!valid) return Json::array();
			card[key] = value;
		}
		out.push_back(std::move(card));
	}
	return out;
}

Json decision_json(const Json& row) {
	Json out = Json::object();
	for (const char* key : {"id", "case_id", "step_id", "kind", "question"}) out[key] = row.at(key);
	out["facts"] = string_array(row.at("facts_json"));
	out["options"] = string_array(row.at("options_json"));
	for (const char* key : {"impact", "decision", "instruction"}) out[key] = row.at(key);
	out["genius_available"] = row.at("genius_available") == Json(1);
	out["genius_cards"] = cards(row.at("genius_cards_json"));
	for (const char* key : {"created_at", "plan_version", "plan_md_ref", "pending_question_id", "human_answer", "human_answered_at"}) out[key] = row.at(key);
	return out;
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "director_cases", kCases);
	org::ensure_table(db, "director_steps", kSteps);
	org::ensure_table(db, "director_decisions", kDecisions);
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> kColumns = {"created_at", "updated_at", "sequence", "genius_available", "plan_version", "pending_question_id", "human_answered_at",
		"stall_ticks", "count", "launched", "next"};
	return kColumns;
}

void insert_case(org::Tx& tx, const Json& row, const std::vector<Json>& steps) {
	insert(tx, "director_cases", kCaseColumns, row);
	for (const auto& step : steps) insert(tx, "director_steps", kStepColumns, step);
}

std::optional<Json> append_step(org::Tx& tx, Json step) {
	if (!find_case(tx, step.at("case_id").get<std::string>())) return std::nullopt;
	step.erase("sequence");	//TS 版の答えでは末尾に付く
	step["sequence"] = tx.first("SELECT COALESCE(MAX(sequence), 0) + 1 AS next FROM director_steps WHERE case_id = ?", {step.at("case_id")})->at("next");
	insert(tx, "director_steps", kStepColumns, step);
	touch(tx, step.at("case_id"), step.at("updated_at"));
	return step;
}

std::optional<Json> find_case(org::Tx& tx, const std::string& id) { return tx.first("SELECT " + kCaseColumns + " FROM director_cases WHERE id = ?", {id}); }
std::optional<Json> find_step(org::Tx& tx, const std::string& id) { return tx.first("SELECT " + kStepColumns + " FROM director_steps WHERE id = ?", {id}); }
std::vector<Json> list_steps(org::Tx& tx, const std::string& case_id) {
	return tx.query("SELECT " + kStepColumns + " FROM director_steps WHERE case_id = ? ORDER BY sequence ASC", {case_id});
}

std::vector<Json> list_decisions(org::Tx& tx, const std::string& case_id) {
	auto rows = tx.query("SELECT * FROM director_decisions WHERE case_id = ? ORDER BY audit_sequence ASC", {case_id});
	for (auto& row : rows) row = decision_json(row);
	return rows;
}

std::vector<Json> list_cases(org::Tx& tx, const std::optional<std::string>& team_id, std::int64_t limit) {
	std::vector<Json> params;
	if (team_id) params.emplace_back(*team_id);
	params.emplace_back(std::clamp<std::int64_t>(limit, 1, 500));
	return tx.query("SELECT " + kCaseColumns + " FROM director_cases" + (team_id ? " WHERE team_id = ?" : "") + " ORDER BY updated_at DESC LIMIT ?", params);
}

Json cases_with_steps(org::Tx& tx, const std::optional<std::string>& team_id, std::int64_t limit) {
	const auto rows = list_cases(tx, team_id, limit);
	Json out = Json::array();
	if (rows.empty()) return out;
	std::vector<Json> ids;
	for (const auto& row : rows) ids.push_back(row.at("id"));
	std::map<std::string, Json> grouped;
	for (auto& step : tx.query("SELECT s.id, s.case_id, s.sequence, s.kind, s.title, s.status, CASE WHEN s.status != 'blocked' THEN NULL " + kRunNote +
			 "WHEN EXISTS (SELECT 1 FROM director_decisions d WHERE d.step_id = s.id AND d.decision = 'ask_human' AND d.plan_version IS NULL AND d.human_answered_at IS NULL) THEN 'human-decision' "
			 "WHEN s.handoff_note IS NOT NULL THEN 'internal-note' ELSE 'not-recorded' END AS blocked_reason "
			 "FROM director_steps s WHERE s.case_id IN (" + marks(ids.size()) + ") ORDER BY s.case_id, s.sequence ASC", ids)) {
		auto& steps = grouped.try_emplace(step.at("case_id").get<std::string>(), Json::array()).first->second;
		step.erase("case_id");
		steps.push_back(std::move(step));
	}
	for (const auto& row : rows) {
		const auto it = grouped.find(row.at("id").get<std::string>());
		out.push_back(Json{{"case", row}, {"steps", it == grouped.end() ? Json::array() : it->second}});
	}
	return out;
}

Json issue_signals(org::Tx& tx, const std::string& team_id, double days, std::int64_t now, std::int64_t max_runs) {
	const auto count = tx.first("SELECT COUNT(*) AS count FROM director_cases WHERE team_id = ?", {team_id});
	const auto blocked = tx.query("SELECT c.id AS case_id, c.title AS case_title, s.id AS step_id, s.title AS step_title, CASE " + kRunNote +
			"ELSE NULL END AS note, s.updated_at FROM director_cases c JOIN director_steps s ON s.case_id = c.id "
			"WHERE c.team_id = ? AND s.status = 'blocked' ORDER BY s.updated_at DESC", {team_id});
	const auto stalled = tx.query("SELECT c.id AS case_id, c.title, c.updated_at FROM director_cases c WHERE c.team_id = ? AND c.updated_at < ? "
		"AND EXISTS (SELECT 1 FROM director_steps s WHERE s.case_id = c.id AND s.status NOT IN ('completed', 'cancelled')) ORDER BY c.updated_at ASC",
		{team_id, static_cast<double>(now) - days * 86'400'000 / 2});
	const auto exhausted = tx.query("SELECT c.id AS case_id, c.title, COUNT(s.id) AS launched FROM director_cases c JOIN director_steps s ON s.case_id = c.id "
		"WHERE c.team_id = ? AND s.delegation_run_id IS NOT NULL GROUP BY c.id, c.title HAVING COUNT(s.id) >= ? ORDER BY launched DESC, c.updated_at ASC", {team_id, max_runs});
	return Json{{"blocked_steps", blocked}, {"stalled_cases", stalled}, {"budget_exhausted_cases", exhausted}, {"case_count", count->at("count")}};
}

std::optional<Json> update_step(org::Tx& tx, const StepChange& change) {
	auto step = find_step(tx, change.id);
	if (!step) return std::nullopt;
	const auto note = change.note.value_or(step->at("handoff_note"));
	std::vector<Json> params{change.status, note, change.now, change.id};
	if (change.expected) params.emplace_back(*change.expected);
	if (tx.exec(std::string("UPDATE director_steps SET status = ?, handoff_note = ?, updated_at = ? WHERE id = ?") + (change.expected ? " AND status = ?" : ""), params) != 1) return std::nullopt;
	if (change.plan_answer && tx.exec("UPDATE director_decisions SET human_answer = ?, human_answered_at = ? WHERE id = ? AND step_id = ? AND plan_version IS NOT NULL AND human_answered_at IS NULL",
			{change.plan_answer->second, change.now, change.plan_answer->first, change.id}) != 1) {
		throw std::runtime_error("Plan answer changed before persistence");
	}
	touch(tx, step->at("case_id"), change.now);
	(*step)["status"] = change.status;
	(*step)["handoff_note"] = note;
	(*step)["updated_at"] = change.now;
	return step;
}

void insert_decision(org::Tx& tx, const Json& record) {
	auto row = record;
	row["facts_json"] = lapilli::json::stringify(record.at("facts"));
	row["options_json"] = lapilli::json::stringify(record.at("options"));
	row["genius_available"] = record.at("genius_available") == Json(true) ? 1 : 0;
	row["genius_cards_json"] = lapilli::json::stringify(record.at("genius_cards"));
	for (const char* key : {"plan_version", "plan_md_ref"}) {
		if (!row.contains(key)) row[key] = nullptr;
	}
	insert(tx, "director_decisions", "id, case_id, step_id, kind, question, facts_json, options_json, impact, decision, instruction, genius_available, genius_cards_json, created_at, plan_version, plan_md_ref", row);
	touch(tx, record.at("case_id"), record.at("created_at"));
}

std::int64_t stall_ticks(org::Tx& tx, const std::string& case_id) {
	const auto row = tx.first("SELECT stall_ticks FROM director_cases WHERE id = ?", {case_id});
	return row ? row->at("stall_ticks").get<std::int64_t>() : 0;
}
void set_stall_ticks(org::Tx& tx, const std::string& case_id, std::int64_t ticks) {
	tx.exec("UPDATE director_cases SET stall_ticks = ? WHERE id = ?", {std::max<std::int64_t>(0, ticks), case_id});
}

std::vector<std::string> teams_with_cases(org::Tx& tx) {
	std::vector<std::string> out;
	for (const auto& row : tx.query("SELECT DISTINCT team_id FROM director_cases WHERE team_id IS NOT NULL ORDER BY team_id")) out.push_back(row.at("team_id").get<std::string>());
	return out;
}

} // namespace concordia::director
