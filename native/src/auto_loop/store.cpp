// Domain: auto-loop
#include "auto_loop/store.hpp"

#include <algorithm>

namespace concordia::auto_loop {

namespace {

constexpr const char* kActivePhases = "('reserved','delegated','pr_submitted','stopping')";
constexpr const char* kAskColumns = "SELECT * FROM auto_loop_asks ";

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }

std::optional<std::int64_t> number_of(const Json& row, const char* column) {
	const auto it = row.find(column);
	return it != row.end() && it->is_number_integer() ? std::optional(it->get<std::int64_t>()) : std::nullopt;
}

LoopTask task_from(const Json& row) {
	return {text(row, "reference"), text(row, "project"), text(row, "title"), text(row, "version"), text(row, "phase"), text(row, "detail"), org::text_of(row, "runId"), org::text_of(row, "category")};
}

Ask::State ask_state(const std::string& name) {
	for (const auto state : {Ask::State::Queued, Ask::State::Waiting, Ask::State::Approved, Ask::State::Declined}) {
		if (name_of(state) == name) return state;
	}
	return Ask::State::Withdrawn;
}

Ask ask_from(const Json& row) {
	Ask out;
	out.id = text(row, "id");
	out.card_id = text(row, "card_id");
	out.reference = text(row, "reference");
	out.project = text(row, "project");
	out.title = text(row, "title");
	out.version = text(row, "version");
	out.scope = federation::parse_approval_scope(text(row, "scope")).value_or(ApprovalScope::Other);
	out.basis = text(row, "basis");
	out.reason = text(row, "reason");
	out.state = ask_state(text(row, "state"));
	out.created_at = number_of(row, "created_at").value_or(0);
	out.answer = org::text_of(row, "answer");
	out.answered_by = org::text_of(row, "answered_by");
	out.answered_at = number_of(row, "answered_at");
	out.used_run_id = org::text_of(row, "used_run_id");
	return out;
}

Labels names(org::Tx& tx, const char* sql, const char* column) {
	Labels out;
	for (const auto& row : tx.query(sql)) out.insert(text(row, column));
	return out;
}

Store::Scope scope_of(org::Tx& tx) {
	return {names(tx, "SELECT code FROM auto_loop_projects", "code"), names(tx, "SELECT label FROM auto_loop_categories", "label"),
		tx.first("SELECT 1 AS n FROM auto_loop_modes WHERE mode='stampede'").has_value()};
}

std::int64_t used_slots(org::Tx& tx) {
	return tx.first(std::string("SELECT count(*) AS n FROM auto_loop_tasks WHERE phase IN ") + kActivePhases).value().at("n").get<std::int64_t>();
}

std::int64_t switch_row(org::Tx& tx, const std::string& table, const std::string& column, const std::string& value, bool enabled) {
	return enabled ? tx.exec("INSERT INTO " + table + " (" + column + ") VALUES (?) ON CONFLICT DO NOTHING", {value}) : tx.exec("DELETE FROM " + table + " WHERE " + column + "=?", {value});
}

} // namespace

std::string_view name_of(Ask::State value) {
	switch (value) {
	case Ask::State::Queued: return "queued";
	case Ask::State::Waiting: return "waiting";
	case Ask::State::Approved: return "approved";
	case Ask::State::Declined: return "declined";
	case Ask::State::Withdrawn: return "withdrawn";
	}
	return "withdrawn";
}

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> columns = {"n", "questionId", "attempt", "startedAt", "created_at", "answered_at"};
	return columns;
}

void ensure_schema(lapilli::sqlite::Database& db) {
	//TS 版も初回の利用で足していた 2 つの列。古い表にだけ足す
	if (const auto columns = db.table_columns("auto_loop_tasks"); !columns.empty()) {
		for (const std::string column : {"category", "stopSessionId"}) {
			if (std::find(columns.begin(), columns.end(), column) == columns.end()) db.exec("ALTER TABLE auto_loop_tasks ADD COLUMN " + column + " TEXT");
		}
	}
	org::ensure_table(db, "auto_loop_projects", "CREATE TABLE auto_loop_projects (code TEXT PRIMARY KEY)");
	org::ensure_table(db, "auto_loop_categories", "CREATE TABLE auto_loop_categories (label TEXT PRIMARY KEY)");
	org::ensure_table(db, "auto_loop_modes", "CREATE TABLE auto_loop_modes (mode TEXT PRIMARY KEY)");
	org::ensure_table(db, "auto_loop_days", "CREATE TABLE auto_loop_days (date TEXT PRIMARY KEY)");
	org::ensure_table(db, "auto_loop_tasks",
		"CREATE TABLE auto_loop_tasks (reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL, phase TEXT NOT NULL, detail TEXT NOT NULL, "
		"runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL, clarification TEXT, category TEXT, stopSessionId TEXT)");
	org::ensure_table(db, "auto_loop_activity",
		"CREATE TABLE auto_loop_activity (date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, title TEXT NOT NULL, phase TEXT NOT NULL, detail TEXT NOT NULL, "
		"PRIMARY KEY (date, reference, phase))");
	org::ensure_table(db, "auto_loop_delivery", "CREATE TABLE auto_loop_delivery (key TEXT PRIMARY KEY, channelId TEXT NOT NULL, startedAt INTEGER NOT NULL, messageId TEXT)");
	org::ensure_table(db, "auto_loop_asks",
		"CREATE TABLE auto_loop_asks (id TEXT PRIMARY KEY, card_id TEXT NOT NULL UNIQUE, reference TEXT NOT NULL, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL, "
		"scope TEXT NOT NULL, basis TEXT NOT NULL, reason TEXT NOT NULL, state TEXT NOT NULL, created_at INTEGER NOT NULL, answer TEXT, answered_by TEXT, answered_at INTEGER, used_run_id TEXT);"
		//同じ作業のことを、同時に 2 つ聞かない
		"CREATE UNIQUE INDEX idx_auto_loop_asks_live ON auto_loop_asks(reference) WHERE state IN ('queued','waiting');"
		"CREATE INDEX idx_auto_loop_asks_state ON auto_loop_asks(state, created_at)");
}

// ---- 切り替え ----

Store::Scope Store::scope() {
	return store_.read([](org::Tx& tx) { return scope_of(tx); });
}

void Store::set_project(const std::string& code, bool enabled) {
	store_.write([&](org::Tx& tx) { return switch_row(tx, "auto_loop_projects", "code", code, enabled); });
}
void Store::set_category(const std::string& label, bool enabled) {
	store_.write([&](org::Tx& tx) { return switch_row(tx, "auto_loop_categories", "label", label, enabled); });
}
void Store::set_stampede(bool enabled) {
	store_.write([&](org::Tx& tx) { return switch_row(tx, "auto_loop_modes", "mode", "stampede", enabled); });
}

Labels Store::claimed() {
	struct Source {
		const char* table;
		const char* column;
		const char* where;
	};
	static constexpr Source kSources[] = {
		{"desk_requests", "task_reference", "task_reference IS NOT NULL"},
		{"launch_proposals", "task_reference", "task_reference IS NOT NULL AND state IN ('pending','site_pending','approved','launched')"},
		{"knowledge_flow_jobs", "task_ref", "task_ref IS NOT NULL"},
		{"taskflow_task_state", "task_path", "source_session IS NOT NULL OR delegation_run_id IS NOT NULL"},
	};
	return store_.read([](org::Tx& tx) {
		Labels out;
		for (const auto& source : kSources) {
			if (!tx.has_table(source.table)) continue;
			for (const auto& row : tx.query(std::string("SELECT ") + source.column + " AS reference FROM " + source.table + " WHERE " + source.where)) out.insert(text(row, "reference"));
		}
		return out;
	});
}

// ---- 作業 ----

std::optional<LoopTask> Store::task(const std::string& reference) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM auto_loop_tasks WHERE reference=?", {reference}); });
	return row ? std::optional(task_from(*row)) : std::nullopt;
}

std::vector<LoopTask> Store::tasks(const std::vector<std::string>& phases) {
	std::string where;
	std::vector<Json> params;
	for (const auto& phase : phases) {
		where += where.empty() ? " WHERE phase IN (?" : ",?";
		params.emplace_back(phase);
	}
	std::vector<LoopTask> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM auto_loop_tasks" + where + (where.empty() ? "" : ")") + " ORDER BY rowid", params); })) out.push_back(task_from(row));
	return out;
}

std::int64_t Store::slots_used() {
	return store_.read([](org::Tx& tx) { return used_slots(tx); });
}

//同じ日・同じ作業・同じ段の行は消して入れ直す (TS 版と同じく並びの最後へ回す)
void Store::activity(org::Tx& tx, const ReportLine& line) const {
	const auto date = business_date(clock_.now_ms());
	tx.exec("DELETE FROM auto_loop_activity WHERE date=? AND reference=? AND phase=?", {date, line.reference, line.phase});
	tx.exec("INSERT INTO auto_loop_activity (date,project,reference,title,phase,detail) VALUES (?,?,?,?,?,?)", {date, line.project, line.reference, line.title, line.phase, line.detail});
}

void Store::record(const Candidate& task, const std::string& version, const std::string& phase, const std::string& detail) {
	store_.write([&](org::Tx& tx) {
		const auto changed = tx.exec(
			"INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,attempt,category) VALUES (?,?,?,?,?,?,1,?) "
			"ON CONFLICT(reference) DO UPDATE SET project=excluded.project, title=excluded.title, version=excluded.version, phase=excluded.phase, detail=excluded.detail, "
			"questionId=NULL, attempt=auto_loop_tasks.attempt+1, clarification=NULL, category=excluded.category WHERE auto_loop_tasks.runId IS NULL",
			{task.reference, task.project, task.title, version, phase, detail, org::or_null(task.category)});
		if (changed > 0 && phase != "preflight_ready") activity(tx, {task.project, task.reference, task.title, phase, detail});
		return changed;
	});
}

std::optional<std::string> Store::reserve(const Candidate& task, const std::string& version, std::int64_t limit, const std::optional<Ask>& approval) {
	const auto run_id = std::string(kReservedRun) + clock_.new_uuid();
	const bool done = store_.write([&](org::Tx& tx) {
		if (!scope_of(tx).covers(task.project, task.category) || !can_reserve(limit, used_slots(tx))) return false;
		//点検の済んだ、同じ中身の行だけを確保する
		if (tx.exec("UPDATE auto_loop_tasks SET phase='reserved', detail='', runId=?, project=?, title=?, category=? WHERE reference=? AND version=? AND runId IS NULL AND phase=?",
				{run_id, task.project, task.title, org::or_null(task.category), task.reference, version, approval ? "preflight_confirmed" : "preflight_ready"}) != 1) return false;
		if (!approval) return true;
		if (tx.exec("UPDATE auto_loop_asks SET used_run_id=? WHERE id=? AND state='approved' AND version=? AND used_run_id IS NULL", {run_id, approval->id, version}) == 1) return true;
		throw std::runtime_error("the approval was used or changed while reserving");
	});
	return done ? std::optional(run_id) : std::nullopt;
}

void Store::attach(const std::string& run_id, const std::string& task_id) {
	const auto attached = std::string(kFederationRun) + task_id;
	store_.write([&](org::Tx& tx) {
		tx.exec("UPDATE auto_loop_asks SET used_run_id=? WHERE used_run_id=?", {attached, run_id});
		const auto row = tx.first("SELECT * FROM auto_loop_tasks WHERE runId=?", {run_id});
		if (!row) throw std::runtime_error("the reserved auto-loop task vanished");
		tx.exec("UPDATE auto_loop_tasks SET runId=?, phase='delegated', detail=? WHERE runId=?", {attached, "連合の台帳に積みました (" + task_id + ")", run_id});
		auto line = task_from(*row);
		activity(tx, {line.project, line.reference, line.title, "delegated", "連合の台帳に積みました (" + task_id + ")"});
		return true;
	});
}

bool Store::advance(const LoopTask& row, const std::string& phase, const std::string& detail) {
	return store_.write([&](org::Tx& tx) {
		if (tx.exec("UPDATE auto_loop_tasks SET phase=?, detail=? WHERE runId=? AND phase=?", {phase, detail, org::or_null(row.run_id), row.phase}) != 1) return false;
		activity(tx, {row.project, row.reference, row.title, phase, detail});
		return true;
	});
}

void Store::release(const std::string& run_id) {
	store_.write([&](org::Tx& tx) {
		const bool approved = tx.exec("UPDATE auto_loop_asks SET used_run_id=NULL WHERE used_run_id=? AND state='approved'", {run_id}) > 0;
		return tx.exec("UPDATE auto_loop_tasks SET phase=?, detail='', runId=NULL WHERE runId=?", {approved ? "preflight_confirmed" : "preflight_ready", run_id});
	});
}

void Store::forget(const std::string& reference) {
	store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM auto_loop_tasks WHERE reference=? AND runId IS NULL", {reference}); });
}

// ---- 人に聞くこと ----

Ask Store::ask(const Candidate& task, const std::string& version, const Verdict& verdict) {
	const auto id = clock_.new_uuid();
	const auto row = store_.write([&](org::Tx& tx) {
		tx.exec("INSERT INTO auto_loop_asks (id,card_id,reference,project,title,version,scope,basis,reason,state,created_at) VALUES (?,?,?,?,?,?,?,?,?,'queued',?)",
			{id, clock_.new_uuid(), task.reference, task.project, task.title, version, std::string(federation::name_of(verdict.scope)), std::string(name_of(verdict.basis)), verdict.reason, clock_.now_ms()});
		tx.exec("INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,attempt,category) VALUES (?,?,?,?,'preflight_needed',?,1,?) "
				"ON CONFLICT(reference) DO UPDATE SET project=excluded.project, title=excluded.title, version=excluded.version, phase=excluded.phase, detail=excluded.detail, runId=NULL, "
				"questionId=NULL, attempt=auto_loop_tasks.attempt+1, clarification=NULL, category=excluded.category",
			{task.reference, task.project, task.title, version, verdict.reason, org::or_null(task.category)});
		activity(tx, {task.project, task.reference, task.title, "preflight_needed", verdict.reason});
		return tx.first(std::string(kAskColumns) + "WHERE id=?", {id}).value();
	});
	return ask_from(row);
}

std::vector<Ask> Store::asks(Ask::State state) {
	std::vector<Ask> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query(std::string(kAskColumns) + "WHERE state=? ORDER BY created_at, rowid", {std::string(name_of(state))}); })) out.push_back(ask_from(row));
	return out;
}

std::optional<Ask> Store::find_ask_by_card(const std::string& card_id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first(std::string(kAskColumns) + "WHERE card_id=?", {card_id}); });
	return row ? std::optional(ask_from(*row)) : std::nullopt;
}

std::optional<Ask> Store::live_ask(const std::string& reference) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first(std::string(kAskColumns) + "WHERE reference=? AND state IN ('queued','waiting')", {reference}); });
	return row ? std::optional(ask_from(*row)) : std::nullopt;
}

std::optional<Ask> Store::approval(const std::string& reference, const std::string& version) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first(std::string(kAskColumns) + "WHERE reference=? AND version=? AND state='approved' AND used_run_id IS NULL ORDER BY answered_at DESC, rowid DESC", {reference, version});
	});
	return row ? std::optional(ask_from(*row)) : std::nullopt;
}

std::optional<Ask> Store::earlier_say(const std::string& reference) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first(std::string(kAskColumns) + "WHERE reference=? AND (basis IN ('runner','lost') OR (state='approved' AND used_run_id IS NULL)) ORDER BY created_at DESC, rowid DESC", {reference});
	});
	return row ? std::optional(ask_from(*row)) : std::nullopt;
}

std::vector<Ask> Store::ready_again() {
	std::vector<Ask> out;
	for (const auto& row : store_.read([](org::Tx& tx) {
			 return tx.query("SELECT a.* FROM auto_loop_asks a JOIN auto_loop_tasks t ON t.reference=a.reference AND t.version=a.version "
							 "WHERE a.state='approved' AND a.used_run_id IS NULL AND a.basis IN ('runner','lost') AND t.phase='preflight_confirmed' AND t.runId IS NULL ORDER BY a.answered_at, a.rowid");
		 })) out.push_back(ask_from(row));
	return out;
}

std::optional<Ask> Store::used_approval(const std::string& run_id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first(std::string(kAskColumns) + "WHERE used_run_id=?", {run_id}); });
	return row ? std::optional(ask_from(*row)) : std::nullopt;
}

bool Store::begin_waiting(const std::string& id, std::int64_t limit) {
	return store_.write([&](org::Tx& tx) {
		if (tx.first("SELECT count(*) AS n FROM auto_loop_asks WHERE state='waiting'").value().at("n").get<std::int64_t>() >= limit) return false;
		const auto row = tx.first(std::string(kAskColumns) + "WHERE id=? AND state='queued'", {id});
		if (!row) return false;
		const auto ask = ask_from(*row);
		tx.exec("UPDATE auto_loop_asks SET state='waiting' WHERE id=?", {id});
		tx.exec("UPDATE auto_loop_tasks SET phase='preconfirm' WHERE reference=? AND runId IS NULL", {ask.reference});
		activity(tx, {ask.project, ask.reference, ask.title, "preconfirm", ask.reason});
		return true;
	});
}

bool Store::decide(const std::string& id, bool approved, const std::string& answer, const std::string& actor) {
	return store_.write([&](org::Tx& tx) {
		const auto row = tx.first(std::string(kAskColumns) + "WHERE id=? AND state='waiting'", {id});
		if (!row) return false;
		const auto ask = ask_from(*row);
		tx.exec("UPDATE auto_loop_asks SET state=?, answer=?, answered_by=?, answered_at=? WHERE id=?", {approved ? "approved" : "declined", answer, actor, clock_.now_ms(), id});
		const std::string phase = approved ? "preflight_confirmed" : "declined";
		tx.exec("UPDATE auto_loop_tasks SET phase=?, detail='' WHERE reference=? AND version=? AND runId IS NULL", {phase, ask.reference, ask.version});
		activity(tx, {ask.project, ask.reference, ask.title, phase, approved ? "判断カードで承認されました。" : "判断カードで見送りになりました。"});
		return true;
	});
}

void Store::withdraw(const Ask& ask, const std::string& then, const std::string& detail) {
	store_.write([&](org::Tx& tx) {
		if (tx.exec("UPDATE auto_loop_asks SET state='withdrawn' WHERE id=? AND state IN ('queued','waiting')", {ask.id}) != 1) return false;
		if (then.empty()) tx.exec("DELETE FROM auto_loop_tasks WHERE reference=? AND runId IS NULL", {ask.reference});
		else tx.exec("UPDATE auto_loop_tasks SET phase=?, detail=? WHERE reference=? AND runId IS NULL", {then, detail, ask.reference});
		return true;
	});
}

// ---- 日報 ----

void Store::register_day() {
	store_.write([&](org::Tx& tx) { return tx.exec("INSERT INTO auto_loop_days (date) VALUES (?) ON CONFLICT DO NOTHING", {business_date(clock_.now_ms())}); });
}

std::vector<std::string> Store::report_dates(const std::string& before) {
	std::vector<std::string> out;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			 return tx.query("SELECT date FROM (SELECT date FROM auto_loop_activity UNION SELECT date FROM auto_loop_days) LEFT JOIN auto_loop_delivery ON key='day:' || date "
							 "WHERE date < ? AND messageId IS NULL ORDER BY date",
				 {before});
		 })) out.push_back(text(row, "date"));
	return out;
}

std::vector<ReportLine> Store::report(const std::string& date) {
	std::vector<ReportLine> out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT project,reference,title,phase,detail FROM auto_loop_activity WHERE date=? ORDER BY project, reference, rowid", {date}); }))
		out.push_back({text(row, "project"), text(row, "reference"), text(row, "title"), text(row, "phase"), text(row, "detail")});
	return out;
}

std::optional<Delivery> Store::delivery(const std::string& key) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT channelId,startedAt,messageId FROM auto_loop_delivery WHERE key=?", {key}); });
	if (!row) return std::nullopt;
	return Delivery{text(*row, "channelId"), number_of(*row, "startedAt").value_or(0), org::text_of(*row, "messageId")};
}

bool Store::reserve_delivery(const std::string& key, const std::string& channel_id) {
	return store_.write([&](org::Tx& tx) { return tx.exec("INSERT INTO auto_loop_delivery (key,channelId,startedAt) VALUES (?,?,?) ON CONFLICT DO NOTHING", {key, channel_id, clock_.now_ms()}); }) == 1;
}

bool Store::retry_delivery(const std::string& key, std::int64_t previous_start) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE auto_loop_delivery SET startedAt=? WHERE key=? AND startedAt=? AND messageId IS NULL", {clock_.now_ms(), key, previous_start});
	}) == 1;
}

void Store::delivered(const std::string& key, const std::string& message_id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE auto_loop_delivery SET messageId=? WHERE key=? AND messageId IS NULL", {message_id, key}); });
}

} // namespace concordia::auto_loop
