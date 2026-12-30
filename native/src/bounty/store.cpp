// Domain: bug-bounty
#include "bounty/store.hpp"

#include <algorithm>

namespace concordia::bounty {

namespace {

const std::vector<std::string> kReportIntegers = {"sensitive", "self_inflicted", "hotfix_eligible", "received_at", "triaged_at", "deployed_at", "withdrawn_at", "triage_started_at",
	"triage_failures", "triage_escalated_at", "info_requested_at", "appeal_requested_at", "appeal_decided_at", "actio_task_attempted_at", "hotfix_started_at", "reward_tokens",
	"actio_done_notified_at"};
const std::vector<std::string> kHistoryIntegers = {"id"};
const std::vector<std::string> kEventIntegers = {"starts_at", "ends_at", "ended_early_at"};

constexpr const char* kSummaryColumns =
	"id, subsidiary_id, project_code, reporter_kind, reporter_id, reporter_session_id, recipient_reporter_id, intake_platform, status, verdict, verdict_reason, severity, sensitive, "
	"self_inflicted, hotfix_eligible, duplicate_of, public_title, public_summary, actio_task_ref, actio_task_error, fix_pr, deploy_code, deploy_hash, close_evidence, closed_by, "
	"received_at, triaged_at, deployed_at, withdrawn_at, updated_at, triage_run_id, triage_started_at, triage_failures, triage_escalated_at, info_requested_at, appeal_requested_at, "
	"appeal_reason, appeal_decided_at, actio_task_attempted_at, hotfix_run_id, hotfix_started_at, reward_state, reward_note, reward_tokens, actio_done_notified_at, event_id";
const std::vector<std::string> kOpen = {"received", "needs_info", "accepted", "fix_pending", "fixing", "fix_submitted"};
const std::vector<std::string> kAwaitingDeploy = {"fix_pending", "fixing", "fix_submitted"};

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS bounty_reporters (
  id TEXT PRIMARY KEY, subsidiary_id TEXT, platform TEXT NOT NULL, platform_user_id TEXT NOT NULL, public_name TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
);
CREATE UNIQUE INDEX IF NOT EXISTS idx_bounty_reporters_identity ON bounty_reporters(COALESCE(subsidiary_id, ''), platform, platform_user_id);
CREATE TABLE IF NOT EXISTS bounty_events (
  id TEXT PRIMARY KEY, title TEXT NOT NULL, starts_at INTEGER NOT NULL, ends_at INTEGER NOT NULL, projects_json TEXT NOT NULL, channels_json TEXT NOT NULL,
  guidance TEXT NOT NULL DEFAULT '', reward_override_json TEXT, created_by TEXT NOT NULL, ended_early_at INTEGER, ended_by TEXT, created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL, CHECK(starts_at < ends_at)
);
CREATE INDEX IF NOT EXISTS idx_bounty_events_window ON bounty_events(ends_at, starts_at);
CREATE TABLE IF NOT EXISTS bounty_reports (
  id TEXT PRIMARY KEY, subsidiary_id TEXT, project_code TEXT, reporter_kind TEXT NOT NULL CHECK(reporter_kind IN ('person', 'session')), reporter_id TEXT,
  reporter_session_id TEXT, recipient_reporter_id TEXT, what_happened TEXT NOT NULL, repro_steps TEXT NOT NULL DEFAULT '',
  intake_platform TEXT NOT NULL CHECK(intake_platform IN ('discord', 'session', 'cocoiru')), intake_key TEXT NOT NULL UNIQUE, intake_ref_json TEXT NOT NULL DEFAULT '{}',
  status TEXT NOT NULL CHECK(status IN ('received', 'needs_info', 'rejected', 'duplicate', 'accepted', 'fix_pending', 'fixing', 'fix_submitted', 'deployed', 'withdrawn')),
  verdict TEXT CHECK(verdict IS NULL OR verdict IN ('accepted', 'duplicate', 'rejected', 'needs_info')), verdict_reason TEXT,
  severity TEXT CHECK(severity IS NULL OR severity IN ('s1', 's2', 's3', 's4')), sensitive INTEGER NOT NULL DEFAULT 1, self_inflicted INTEGER, hotfix_eligible INTEGER,
  duplicate_of TEXT, public_title TEXT, public_summary TEXT, actio_task_ref TEXT, actio_task_error TEXT, fix_pr TEXT, deploy_code TEXT, deploy_hash TEXT, close_evidence TEXT,
  closed_by TEXT, received_at INTEGER NOT NULL, triaged_at INTEGER, deployed_at INTEGER, withdrawn_at INTEGER, updated_at INTEGER NOT NULL,
  triage_run_id TEXT, triage_started_at INTEGER, triage_failures INTEGER NOT NULL DEFAULT 0, triage_escalated_at INTEGER, info_requested_at INTEGER, appeal_requested_at INTEGER,
  appeal_reason TEXT, appeal_decided_at INTEGER, actio_task_attempted_at INTEGER, hotfix_run_id TEXT, hotfix_started_at INTEGER,
  reward_state TEXT CHECK(reward_state IS NULL OR reward_state IN ('granted', 'skipped', 'revoked')), reward_note TEXT, reward_tokens INTEGER, actio_done_notified_at INTEGER,
  event_id TEXT REFERENCES bounty_events(id)
);
CREATE INDEX IF NOT EXISTS idx_bounty_reports_status ON bounty_reports(status, received_at);
CREATE INDEX IF NOT EXISTS idx_bounty_reports_project ON bounty_reports(project_code, status);
CREATE INDEX IF NOT EXISTS idx_bounty_reports_reporter ON bounty_reports(reporter_id, received_at DESC);
CREATE INDEX IF NOT EXISTS idx_bounty_reports_session ON bounty_reports(reporter_session_id, received_at DESC);
CREATE INDEX IF NOT EXISTS idx_bounty_reports_recipient ON bounty_reports(recipient_reporter_id);
CREATE TABLE IF NOT EXISTS bounty_report_events (
  id INTEGER PRIMARY KEY AUTOINCREMENT, report_id TEXT NOT NULL, kind TEXT NOT NULL, from_value TEXT, to_value TEXT,
  actor_kind TEXT NOT NULL CHECK(actor_kind IN ('ai', 'human', 'system')), actor_id TEXT, created_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_bounty_report_events_report ON bounty_report_events(report_id, id);
)SQL";

std::string marks(std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += i == 0 ? "?" : ", ?";
	return out;
}

void append(std::vector<Json>& params, const std::vector<std::string>& values) { params.insert(params.end(), values.begin(), values.end()); }

std::vector<Json> reports_where(org::Tx& tx, const std::string& rest, const std::vector<Json>& params) {
	return tx.query("SELECT * FROM bounty_reports WHERE " + rest, params, kReportIntegers);
}
std::optional<Json> report_where(org::Tx& tx, const char* column, const std::string& value) {
	return tx.first(std::string("SELECT * FROM bounty_reports WHERE ") + column + " = ?", {value}, kReportIntegers);
}

void insert_history(org::Tx& tx, const std::string& id, const HistoryEntry& entry, std::int64_t now) {
	tx.exec("INSERT INTO bounty_report_events(report_id, kind, from_value, to_value, actor_kind, actor_id, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)",
		{id, entry.kind, org::or_null(entry.from), org::or_null(entry.to), entry.actor_kind, org::or_null(entry.actor_id), now});
}

//patch の列と更新時刻を書く。列の名前はこのプログラムの中で書いた物だけ
bool write_patch(org::Tx& tx, const std::string& id, const std::optional<std::string>& expected, const Json& patch, std::int64_t now) {
	std::string sets = "updated_at = ?";
	std::vector<Json> params = {now};
	for (const auto& [column, value] : patch.items()) {
		sets += ", " + column + " = ?";
		params.push_back(value);
	}
	params.emplace_back(id);
	if (expected) params.emplace_back(*expected);
	return tx.exec("UPDATE bounty_reports SET " + sets + " WHERE id = ?" + (expected ? " AND status = ?" : ""), params) > 0;
}

std::optional<Json> reporter_in(org::Tx& tx, const PersonKey& key) {
	return tx.first("SELECT * FROM bounty_reporters WHERE COALESCE(subsidiary_id, '') = ? AND platform = ? AND platform_user_id = ?",
		{key.company_id.value_or(""), key.platform, key.user_id});
}

Json ensure_reporter_in(org::Tx& tx, const org::Clock& clock, const PersonKey& key, std::int64_t now) {
	if (auto existing = reporter_in(tx, key)) return *existing;
	tx.exec("INSERT INTO bounty_reporters(id, subsidiary_id, platform, platform_user_id, public_name, created_at, updated_at) VALUES (?, ?, ?, ?, NULL, ?, ?)",
		{clock.id("bp_"), org::or_null(key.company_id), key.platform, key.user_id, now, now});
	return reporter_in(tx, key).value();
}

//文字列の配列。壊れていれば空
std::vector<std::string> list_of(const Json& row, const char* column) {
	std::vector<std::string> out;
	const auto parsed = lapilli::json::try_parse(row.at(column).get<std::string>());
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (item.is_string()) out.push_back(item.get<std::string>());
	}
	return out;
}

Event to_event(const Json& row) {
	Event out;
	out.id = row.at("id").get<std::string>();
	out.fields = {row.at("title").get<std::string>(), row.at("starts_at").get<std::int64_t>(), row.at("ends_at").get<std::int64_t>(), list_of(row, "projects_json"),
		list_of(row, "channels_json"), row.at("guidance").get<std::string>()};
	if (!row.at("ended_early_at").is_null()) out.ended_early_at = row.at("ended_early_at").get<std::int64_t>();
	out.ended_by = org::text_of(row, "ended_by");
	out.created_by = row.at("created_by").get<std::string>();
	out.created_at = row.at("created_at").get<std::int64_t>();
	out.updated_at = row.at("updated_at").get<std::int64_t>();
	return out;
}

std::vector<Event> events_where(org::Tx& tx, const std::string& rest, const std::vector<Json>& params) {
	std::vector<Event> out;
	for (const auto& row : tx.query("SELECT * FROM bounty_events " + rest, params, kEventIntegers)) out.push_back(to_event(row));
	return out;
}

std::string dump(const std::vector<std::string>& values) { return lapilli::json::stringify(Json(values)); }

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	db.exec(kSchema);
	const auto columns = db.table_columns("bounty_reports");
	for (const char* column : {"triage_run_id", "actio_done_notified_at", "event_id"}) {
		if (std::find(columns.begin(), columns.end(), column) == columns.end()) {
			throw std::runtime_error(std::string("bounty_reports has no column ") + column + " (apply the TS migrations first)");
		}
	}
	db.exec("CREATE INDEX IF NOT EXISTS idx_bounty_reports_event ON bounty_reports(event_id, received_at)");
}

//---- 報告

Store::Created Store::create_report(const Json& input, const std::string& actor_kind, const std::optional<std::string>& actor_id, std::int64_t now) {
	return store_.write([&](org::Tx& tx) -> Created {
		if (auto existing = report_where(tx, "intake_key", input.at("intake_key").get<std::string>())) return {*existing, false};
		const auto id = clock_.id("br_");
		std::string names = "id, received_at, updated_at";
		std::vector<Json> params = {id, now, now};
		for (const auto& [column, value] : input.items()) {
			names += ", " + column;
			params.push_back(value);
		}
		tx.exec("INSERT INTO bounty_reports(" + names + ") VALUES (" + marks(params.size()) + ")", params);
		insert_history(tx, id, {"received", actor_kind, actor_id, std::nullopt, input.at("status").get<std::string>()}, now);
		return {report_where(tx, "id", id).value(), true};
	});
}

std::optional<Json> Store::report(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return report_where(tx, "id", id); });
}

std::optional<Json> Store::report_by_key(const std::string& intake_key) {
	return store_.read([&](org::Tx& tx) { return report_where(tx, "intake_key", intake_key); });
}

bool Store::move(const Json& report, const std::string& to, const Json& patch, const HistoryEntry& entry, std::int64_t now) {
	const auto id = report.at("id").get<std::string>();
	const auto from = report.at("status").get<std::string>();
	return store_.write([&](org::Tx& tx) {
		auto values = patch;
		values["status"] = to;
		if (!write_patch(tx, id, from, values, now)) return false;
		insert_history(tx, id, {entry.kind, entry.actor_kind, entry.actor_id, from, to}, now);
		return true;
	});
}

bool Store::update(const std::string& id, const std::optional<std::string>& expected, const Json& patch, const std::optional<HistoryEntry>& entry, std::int64_t now) {
	return store_.write([&](org::Tx& tx) {
		if (!write_patch(tx, id, expected, patch, now)) return false;
		if (entry) insert_history(tx, id, *entry, now);
		return true;
	});
}

void Store::record(const std::string& id, const HistoryEntry& entry, std::int64_t now) {
	store_.write([&](org::Tx& tx) {
		insert_history(tx, id, entry, now);
		return true;
	});
}

std::vector<Json> Store::history(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM bounty_report_events WHERE report_id = ? ORDER BY id", {id}, kHistoryIntegers); });
}

Page Store::list(const ListFilter& filter, std::int64_t limit, std::int64_t offset) {
	std::string where;
	std::vector<Json> params;
	const auto add = [&](const char* column, const std::optional<std::string>& value, bool empty_is_null) {
		if (!value) return;
		where += std::string(where.empty() ? "WHERE " : " AND ") + column + (empty_is_null && value->empty() ? " IS NULL" : " = ?");
		if (!empty_is_null || !value->empty()) params.emplace_back(*value);
	};
	add("status", filter.status, false);
	add("project_code", filter.project, false);
	add("subsidiary_id", filter.company, true);
	add("event_id", filter.event, true);
	return store_.read([&](org::Tx& tx) {
		Page page;
		page.total = tx.first("SELECT COUNT(*) AS n FROM bounty_reports " + where, params).value().at("n").get<std::int64_t>();
		params.emplace_back(limit);
		params.emplace_back(offset);
		page.rows = tx.query(std::string("SELECT ") + kSummaryColumns + " FROM bounty_reports " + where + " ORDER BY received_at DESC, id DESC LIMIT ? OFFSET ?", params, kReportIntegers);
		return page;
	});
}

std::vector<Json> Store::with_status(const std::vector<std::string>& statuses, std::int64_t limit) {
	std::vector<Json> params;
	append(params, statuses);
	params.emplace_back(limit);
	return store_.read([&](org::Tx& tx) { return reports_where(tx, "status IN (" + marks(statuses.size()) + ") ORDER BY received_at, id LIMIT ?", params); });
}

std::vector<Json> Store::open_for_project(const std::string& project, const std::string& exclude_id, std::int64_t limit) {
	std::vector<Json> params = {project, exclude_id};
	append(params, kOpen);
	params.emplace_back(limit);
	return store_.read([&](org::Tx& tx) {
		return reports_where(tx, "project_code = ? AND id <> ? AND duplicate_of IS NULL AND status IN (" + marks(kOpen.size()) + ") ORDER BY received_at DESC LIMIT ?", params);
	});
}

std::int64_t Store::hotfixes_since(const std::string& project, std::int64_t since) {
	return store_.read([&](org::Tx& tx) {
		return tx.first("SELECT COUNT(*) AS n FROM bounty_reports WHERE project_code = ? AND hotfix_started_at >= ?", {project, since}).value().at("n").get<std::int64_t>();
	});
}

std::vector<Json> Store::awaiting_deploy(const std::string& project, const std::vector<std::string>& pull_requests) {
	if (pull_requests.empty()) return {};
	std::vector<Json> params = {project};
	append(params, pull_requests);
	append(params, kAwaitingDeploy);
	return store_.read([&](org::Tx& tx) {
		return reports_where(tx, "project_code = ? AND fix_pr IN (" + marks(pull_requests.size()) + ") AND status IN (" + marks(kAwaitingDeploy.size()) + ") ORDER BY received_at", params);
	});
}

std::vector<Json> Store::accepted_for_project(const std::string& project, std::int64_t limit) {
	return store_.read([&](org::Tx& tx) {
		return tx.query(std::string("SELECT ") + kSummaryColumns + " FROM bounty_reports WHERE project_code = ? AND verdict = 'accepted' ORDER BY received_at DESC LIMIT ?", {project, limit},
			kReportIntegers);
	});
}

//---- 報告者

std::optional<Json> Store::reporter(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM bounty_reporters WHERE id = ?", {id}); });
}

std::optional<Json> Store::reporter_by_key(const PersonKey& key) {
	return store_.read([&](org::Tx& tx) { return reporter_in(tx, key); });
}

Json Store::ensure_reporter(const PersonKey& key, std::int64_t now) {
	return store_.write([&](org::Tx& tx) { return ensure_reporter_in(tx, clock_, key, now); });
}

Json Store::set_public_name(const PersonKey& key, const std::optional<std::string>& name, std::int64_t now) {
	return store_.write([&](org::Tx& tx) {
		const auto row = ensure_reporter_in(tx, clock_, key, now);
		tx.exec("UPDATE bounty_reporters SET public_name = ?, updated_at = ? WHERE id = ?", {org::or_null(name), now, row.at("id")});
		return reporter_in(tx, key).value();
	});
}

std::optional<std::string> Store::public_name_for(const Json& report) {
	const auto id = org::text_of(report, report.at("reporter_kind") == "person" ? "reporter_id" : "recipient_reporter_id");
	const auto row = id ? reporter(*id) : std::nullopt;
	return row ? org::text_of(*row, "public_name") : std::nullopt;
}

//---- 企画

Event Store::create_event(const EventFields& fields, const std::string& created_by, std::int64_t now) {
	const auto id = clock_.id("be_");
	return store_.write([&](org::Tx& tx) {
		tx.exec("INSERT INTO bounty_events(id, title, starts_at, ends_at, projects_json, channels_json, guidance, reward_override_json, created_by, created_at, updated_at) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, NULL, ?, ?, ?)",
			{id, fields.title, fields.starts_at, fields.ends_at, dump(fields.projects), dump(fields.channels), fields.guidance, created_by, now, now});
		return events_where(tx, "WHERE id = ?", {id}).at(0);
	});
}

std::optional<Event> Store::event(const std::string& id) {
	auto rows = store_.read([&](org::Tx& tx) { return events_where(tx, "WHERE id = ?", {id}); });
	return rows.empty() ? std::nullopt : std::optional(std::move(rows.front()));
}

std::vector<Event> Store::events() {
	return store_.read([](org::Tx& tx) { return events_where(tx, "ORDER BY starts_at DESC, id DESC", {}); });
}

std::vector<Event> Store::open_events(std::int64_t now) {
	return store_.read([&](org::Tx& tx) {
		return events_where(tx, "WHERE starts_at <= ? AND ends_at > ? AND (ended_early_at IS NULL OR ended_early_at > ?) ORDER BY ends_at, starts_at, id", {now, now, now});
	});
}

bool Store::update_event(const Event& current, const EventFields& fields, std::int64_t now) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE bounty_events SET title = ?, starts_at = ?, ends_at = ?, projects_json = ?, channels_json = ?, guidance = ?, reward_override_json = NULL, updated_at = ? "
					   "WHERE id = ? AND updated_at = ? AND ended_early_at IS NULL",
				   {fields.title, fields.starts_at, fields.ends_at, dump(fields.projects), dump(fields.channels), fields.guidance, now, current.id, current.updated_at}) > 0;
	});
}

bool Store::end_event(const std::string& id, const std::string& ended_by, std::int64_t now) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE bounty_events SET ended_early_at = ?, ended_by = ?, updated_at = ? WHERE id = ? AND ended_early_at IS NULL AND ends_at > ?", {now, ended_by, now, id, now}) > 0;
	});
}

} // namespace concordia::bounty
