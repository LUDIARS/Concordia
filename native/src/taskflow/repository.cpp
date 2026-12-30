// Domain: taskflow
// 棚卸しと確認チェックシートの保存 (TS 版 triage-repository.ts・confirmation-repository.ts の写し)。説明は repository.hpp。
#include "taskflow/repository.hpp"

#include <algorithm>

namespace concordia::taskflow {

using lapilli::Json;
using lapilli::sqlite::Statement;

namespace {

//TS 版の移行 181 と同じ形
constexpr const char* kTriageSchema = R"SQL(
CREATE TABLE IF NOT EXISTS actio_triage_days (
  date TEXT PRIMARY KEY, started INTEGER NOT NULL, report TEXT, delivery TEXT NOT NULL DEFAULT 'pending'
);
CREATE TABLE IF NOT EXISTS actio_triage_proposals (
  id TEXT PRIMARY KEY, date TEXT NOT NULL, plan TEXT NOT NULL, decision TEXT NOT NULL DEFAULT 'pending',
  actor TEXT, results TEXT NOT NULL DEFAULT '{}', question_id INTEGER UNIQUE,
  card_claimed INTEGER NOT NULL DEFAULT 0, result_claimed INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS actio_triage_writes (
  binding_key TEXT NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL,
  PRIMARY KEY (binding_key, task_id, revision)
);
)SQL";

//TS 版の移行 184 (CONFIRMATION_SCHEMA) と同じ形
constexpr const char* kChecksheetSchema = R"SQL(
CREATE TABLE IF NOT EXISTS actio_checksheet_days (
  day TEXT PRIMARY KEY, discovery_failed INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS actio_checksheet_projects (
  id INTEGER PRIMARY KEY, day TEXT NOT NULL, name TEXT NOT NULL, binding_key TEXT NOT NULL, error TEXT
);
CREATE INDEX IF NOT EXISTS actio_checksheet_projects_day ON actio_checksheet_projects (day);
CREATE TABLE IF NOT EXISTS actio_checksheet_items (
  project INTEGER NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL, title TEXT NOT NULL, prs TEXT NOT NULL,
  PRIMARY KEY (project, task_id)
);
CREATE TABLE IF NOT EXISTS actio_checksheet_decisions (
  id TEXT PRIMARY KEY, task_id TEXT NOT NULL, revision TEXT NOT NULL, project INTEGER NOT NULL,
  action TEXT NOT NULL, note TEXT NOT NULL, actor TEXT NOT NULL, at INTEGER NOT NULL, outcome TEXT NOT NULL,
  UNIQUE (task_id, revision)
);
CREATE INDEX IF NOT EXISTS actio_checksheet_queue ON actio_checksheet_decisions (outcome, at);
)SQL";

struct TableColumns {
	const char* table;
	std::vector<std::string> columns;
};

const std::vector<TableColumns>& required_tables() {
	static const std::vector<TableColumns> tables{
		{"actio_triage_days", {"date", "started", "report", "delivery"}},
		{"actio_triage_proposals", {"id", "date", "plan", "decision", "actor", "results", "question_id", "card_claimed", "result_claimed"}},
		{"actio_triage_writes", {"binding_key", "task_id", "revision"}},
		{"actio_checksheet_days", {"day", "discovery_failed"}},
		{"actio_checksheet_projects", {"id", "day", "name", "binding_key", "error"}},
		{"actio_checksheet_items", {"project", "task_id", "revision", "title", "prs"}},
		{"actio_checksheet_decisions", {"id", "task_id", "revision", "project", "action", "note", "actor", "at", "outcome"}},
	};
	return tables;
}

// 古い revision の未解決の書き込みが同じタスクへの次の書き込みを止める (TS 版 decisionForItem)
constexpr const char* kDecisionForItem = R"SQL(SELECT matching.id FROM actio_checksheet_decisions matching
  WHERE matching.task_id = i.task_id AND (matching.revision = i.revision OR matching.outcome IN ('applying', 'unknown', 'done', 'queued'))
  ORDER BY matching.at DESC, matching.rowid DESC LIMIT 1)SQL";

std::string active_json(const std::set<std::string>& active) {
	Json out = Json::array();
	for (const auto& id : active) out.push_back(id);
	return lapilli::json::stringify(out);
}

std::optional<std::string> opt_text(const Statement& s, int index) { return s.column_optional<std::string>(index); }

} // namespace

void ensure_triage_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	for (const auto& [table, columns] : required_tables()) {
		const auto existing = db.table_columns(table);
		if (existing.empty()) continue;
		std::string missing;
		for (const auto& name : columns) {
			if (std::find(existing.begin(), existing.end(), name) == existing.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw TriageSchemaError(std::string(table) + " lacks columns: " + missing);
	}
	db.exec(kTriageSchema);
	db.exec(kChecksheetSchema);
	tx.commit();
}

TriageRepository::TriageRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

bool TriageRepository::reserve(const std::string& date, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO actio_triage_days (date, started) VALUES (?, ?) ON CONFLICT DO NOTHING");
	stmt.bind_all(date, now_ms);
	return stmt.run().changes == 1;
}

void TriageRepository::save(const TriageReport& report, const std::vector<TriageProposal>& plans,
	const std::vector<ConfirmationProject>& confirmations) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	for (const auto& plan : plans) {
		auto insert = db_.prepare("INSERT INTO actio_triage_proposals (id, date, plan) VALUES (?, ?, ?)");
		insert.bind_all(plan.id, plan.date, lapilli::json::stringify(proposal_json(plan)));
		insert.run();
	}
	{
		auto day = db_.prepare("INSERT INTO actio_checksheet_days VALUES (?, ?)");
		day.bind_all(report.date, static_cast<std::int64_t>(report.discovery_failed ? 1 : 0));
		day.run();
	}
	for (const auto& project : confirmations) {
		auto insert = db_.prepare("INSERT INTO actio_checksheet_projects (day, name, binding_key, error) VALUES (?, ?, ?, ?) RETURNING id");
		insert.bind_all(report.date, project.name, project.binding_key, project.error);
		const auto id = insert.first([](const Statement& s) { return s.column_int64(0); });
		for (const auto& item : project.items) {
			Json prs = Json::array();
			for (const auto& pr : item.prs) prs.push_back(pr);
			auto row = db_.prepare("INSERT INTO actio_checksheet_items VALUES (?, ?, ?, ?, ?)");
			row.bind_all(*id, item.id, item.revision, item.title, lapilli::json::stringify(prs));
			row.run();
		}
	}
	auto update = db_.prepare("UPDATE actio_triage_days SET report = ? WHERE date = ?");
	update.bind_all(lapilli::json::stringify(report_json(report)), report.date);
	update.run();
	tx.commit();
}

std::optional<ChecksheetDay> TriageRepository::checksheet_day(const std::optional<std::string>& date) {
	std::optional<std::string> found;
	{
		const std::lock_guard lock(mutex_);
		if (date && !date->empty()) {	//TS 版の date ? … : … と同じく空は「最新」
			auto stmt = db_.prepare("SELECT date FROM actio_triage_days WHERE date = ?");
			stmt.bind_all(*date);
			found = stmt.first([](const Statement& s) { return s.column_text(0); });
		} else {
			auto stmt = db_.prepare("SELECT date FROM actio_triage_days ORDER BY date DESC LIMIT 1");
			found = stmt.first([](const Statement& s) { return s.column_text(0); });
		}
	}
	if (!found) return std::nullopt;
	const auto saved = checksheet_discovery_failed(*found);
	return ChecksheetDay{*found, saved.value_or(false), saved.has_value()};
}

std::optional<DayRow> TriageRepository::day(const std::optional<std::string>& date) {
	const std::lock_guard lock(mutex_);
	const auto read = [](const Statement& s) {
		return DayRow{s.column_text(0), s.column_int64(1), opt_text(s, 2), s.column_text(3)};
	};
	if (date && !date->empty()) {
		auto stmt = db_.prepare("SELECT date, started, report, delivery FROM actio_triage_days WHERE date = ?");
		stmt.bind_all(*date);
		return stmt.first(read);
	}
	auto stmt = db_.prepare("SELECT date, started, report, delivery FROM actio_triage_days ORDER BY date DESC LIMIT 1");
	return stmt.first(read);
}

std::vector<StoredProposal> TriageRepository::query_proposals(std::string_view sql, const std::optional<std::string>& arg) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(sql);
	if (arg) stmt.bind_all(*arg);
	std::vector<StoredProposal> out;
	stmt.for_each([&](const Statement& s) {
		StoredProposal row;
		row.plan = parse_proposal(lapilli::json::parse(s.column_text(0)));
		row.decision = s.column_text(1);
		row.actor = opt_text(s, 2);
		row.results = lapilli::json::parse(s.column_text(3));
		row.card_claimed = s.column_int64(4) == 1;
		row.result_claimed = s.column_int64(5) == 1;
		out.push_back(std::move(row));
	});
	return out;
}

std::vector<StoredProposal> TriageRepository::proposals(const std::string& date) {
	return query_proposals("SELECT plan, decision, actor, results, card_claimed, result_claimed FROM actio_triage_proposals "
						   "WHERE date = ? ORDER BY rowid",
		date);
}

std::vector<StoredProposal> TriageRepository::approved() {
	return query_proposals("SELECT plan, decision, actor, results, card_claimed, result_claimed FROM actio_triage_proposals "
						   "WHERE decision = 'approved' ORDER BY rowid",
		std::nullopt);
}

std::vector<StoredProposal> TriageRepository::pending() {
	return query_proposals("SELECT plan, decision, actor, results, card_claimed, result_claimed FROM actio_triage_proposals "
						   "WHERE decision = 'pending' ORDER BY rowid",
		std::nullopt);
}

std::optional<StoredProposal> TriageRepository::proposal(const std::string& id) {
	auto rows = query_proposals("SELECT plan, decision, actor, results, card_claimed, result_claimed FROM actio_triage_proposals WHERE id = ?", id);
	if (rows.empty()) return std::nullopt;
	return std::move(rows.front());
}

bool TriageRepository::claim_application(const std::string& id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_proposals SET decision = 'applying' WHERE id = ? AND decision = 'approved'");
	stmt.bind_all(id);
	return stmt.run().changes == 1;
}

bool TriageRepository::claim_write(const std::string& binding_key, const TriageTarget& target) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO actio_triage_writes (binding_key, task_id, revision) VALUES (?, ?, ?) ON CONFLICT DO NOTHING");
	stmt.bind_all(binding_key, target.id, target.revision);
	return stmt.run().changes == 1;
}

void TriageRepository::release_unchanged_write(const std::string& binding_key, const TriageTarget& target) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM actio_triage_writes WHERE binding_key = ? AND task_id = ? AND revision = ?");
	stmt.bind_all(binding_key, target.id, target.revision);
	stmt.run();
}

void TriageRepository::record_results(const std::string& id, const Json& results, bool done) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_proposals SET decision = ?, results = ? WHERE id = ? AND decision = 'applying'");
	stmt.bind_all(std::string(done ? "finished" : "applying"), lapilli::json::stringify(results), id);
	stmt.run();
}

bool TriageRepository::claim_delivery(const std::string& date) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_days SET delivery = 'sending' WHERE date = ? AND report IS NOT NULL AND delivery = 'pending'");
	stmt.bind_all(date);
	return stmt.run().changes == 1;
}

void TriageRepository::sent(const std::string& date) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_days SET delivery = 'sent' WHERE date = ?");
	stmt.bind_all(date);
	stmt.run();
}

bool TriageRepository::claim_card(const std::string& id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_proposals SET card_claimed = 1 WHERE id = ? AND card_claimed = 0 AND decision = 'pending'");
	stmt.bind_all(id);
	return stmt.run().changes == 1;
}

bool TriageRepository::claim_result_notice(const std::string& id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_proposals SET result_claimed = 1 WHERE id = ? AND result_claimed = 0 "
							"AND decision IN ('applying', 'finished')");
	stmt.bind_all(id);
	return stmt.run().changes == 1;
}

bool TriageRepository::decide(const std::string& id, const std::string& actor, const std::string& decision) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_triage_proposals SET decision = ?, actor = ? WHERE id = ? AND decision = 'pending'");
	stmt.bind_all(decision, actor, id);
	return stmt.run().changes == 1;
}

std::optional<bool> TriageRepository::checksheet_discovery_failed(const std::string& day) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT discovery_failed FROM actio_checksheet_days WHERE day = ?");
	stmt.bind_all(day);
	return stmt.first([](const Statement& s) { return s.column_int64(0) == 1; });
}

std::vector<ChecksheetProject> TriageRepository::checksheet_projects(const std::string& day, const std::set<std::string>& active) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string(R"SQL(
      SELECT p.id, p.name, p.error, COUNT(i.task_id) AS total,
        COUNT(CASE WHEN d.outcome = 'unknown' OR (d.outcome = 'applying' AND running.value IS NULL) THEN 1 END) AS unknown,
        COUNT(CASE WHEN d.outcome = 'queued' OR running.value IS NOT NULL THEN 1 END) AS queued
      FROM actio_checksheet_projects p
      LEFT JOIN actio_checksheet_items i ON i.project = p.id
      LEFT JOIN actio_checksheet_decisions d ON d.id = ()SQL") + kDecisionForItem + R"SQL()
      LEFT JOIN json_each(?) running ON running.value = d.id AND d.outcome = 'applying'
      WHERE p.day = ?
      GROUP BY p.id ORDER BY p.name, p.id
    )SQL");
	stmt.bind_all(active_json(active), day);
	std::vector<ChecksheetProject> out;
	stmt.for_each([&](const Statement& s) {
		out.push_back({s.column_int64(0), s.column_text(1), opt_text(s, 2), s.column_int64(3), s.column_int64(4), s.column_int64(5)});
	});
	return out;
}

std::optional<std::vector<ChecksheetItem>> TriageRepository::checksheet_page(const std::string& day, std::int64_t project, std::int64_t page,
	const std::set<std::string>& active) {
	const std::lock_guard lock(mutex_);
	{
		auto exists = db_.prepare("SELECT 1 FROM actio_checksheet_projects WHERE id = ? AND day = ?");
		exists.bind_all(project, day);
		if (!exists.first([](const Statement&) { return true; })) return std::nullopt;
	}
	auto stmt = db_.prepare(std::string(R"SQL(
      SELECT i.task_id AS taskId, i.title, i.revision, i.prs,
        d.outcome, d.id AS decisionId, d.action, d.note, d.actor, d.at
      FROM actio_checksheet_items i
      LEFT JOIN actio_checksheet_decisions d ON d.id = ()SQL") + kDecisionForItem + R"SQL()
      WHERE i.project = ? ORDER BY i.task_id LIMIT ? OFFSET ?
    )SQL");
	stmt.bind_all(project, kConfirmationPageSize, page * kConfirmationPageSize);
	std::vector<ChecksheetItem> out;
	stmt.for_each([&](const Statement& s) {
		ChecksheetItem item;
		item.task_id = s.column_text(0);
		item.title = s.column_text(1);
		item.revision = s.column_text(2);
		item.prs = lapilli::json::parse(s.column_text(3));
		item.outcome = opt_text(s, 4);
		item.decision_id = opt_text(s, 5);
		item.action = opt_text(s, 6);
		item.note = opt_text(s, 7);
		item.actor = opt_text(s, 8);
		item.at = s.column_optional<std::int64_t>(9);
		if (item.outcome == std::optional<std::string>("applying")) {
			item.outcome = item.decision_id && active.contains(*item.decision_id) ? "queued" : "unknown";
		}
		out.push_back(std::move(item));
	});
	return out;
}

std::int64_t TriageRepository::submit(const std::string& day, std::int64_t project, const std::vector<ConfirmationSelection>& selections,
	const std::string& actor, std::int64_t at, const std::function<std::string()>& new_id) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	std::int64_t accepted = 0;
	for (const auto& selection : selections) {
		auto stmt = db_.prepare(R"SQL(
          INSERT OR IGNORE INTO actio_checksheet_decisions
          SELECT ?, i.task_id, i.revision, i.project, ?, ?, ?, ?, 'queued'
          FROM actio_checksheet_items i JOIN actio_checksheet_projects p ON p.id = i.project
          WHERE p.day = ? AND i.project = ? AND i.task_id = ? AND i.revision = ?
            AND NOT EXISTS (SELECT 1 FROM actio_checksheet_decisions d WHERE d.task_id = i.task_id
              AND d.outcome IN ('queued', 'applying', 'unknown', 'done'))
        )SQL");
		stmt.bind_all(new_id(), std::string(confirmation_action_name(selection.action)), selection.note, actor, at, day, project,
			selection.task_id, selection.revision);
		accepted += stmt.run().changes;
	}
	tx.commit();
	return accepted;
}

std::vector<ConfirmationJob> TriageRepository::queued() {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(R"SQL(
      SELECT d.id, d.action, d.note, d.actor, d.at, i.task_id AS taskId, i.title, i.revision, p.binding_key AS bindingKey
      FROM actio_checksheet_decisions d
      JOIN actio_checksheet_items i ON i.task_id = d.task_id AND i.project = d.project
      JOIN actio_checksheet_projects p ON p.id = d.project WHERE d.outcome = 'queued' ORDER BY d.at, d.rowid LIMIT 4
    )SQL");
	std::vector<ConfirmationJob> out;
	stmt.for_each([&](const Statement& s) {
		ConfirmationJob job;
		job.id = s.column_text(0);
		job.action = s.column_text(1) == "problem" ? ConfirmationAction::problem : ConfirmationAction::confirmed;
		job.note = s.column_text(2);
		job.actor = s.column_text(3);
		job.at = s.column_int64(4);
		job.task_id = s.column_text(5);
		job.title = s.column_text(6);
		job.revision = s.column_text(7);
		job.binding_key = s.column_text(8);
		out.push_back(std::move(job));
	});
	return out;
}

bool TriageRepository::claim(const std::string& id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_checksheet_decisions SET outcome = 'applying' WHERE id = ? AND outcome = 'queued'");
	stmt.bind_all(id);
	return stmt.run().changes == 1;
}

void TriageRepository::finish(const std::string& id, const std::string& outcome) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE actio_checksheet_decisions SET outcome = ? WHERE id = ? AND outcome = 'applying'");
	stmt.bind_all(outcome, id);
	stmt.run();
}

} // namespace concordia::taskflow
