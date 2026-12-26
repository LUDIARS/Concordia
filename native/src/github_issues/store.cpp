// Domain: github-issue-workflow
#include "github_issues/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::github_issues {

namespace {

const std::vector<std::string> kIntegers{"issue_number", "created_at", "updated_at"};

Run run_from(const Json& row) {
	const auto text = [&](const char* column) { return org::text_of(row, column).value_or(""); };
	Run run;
	run.id = text("id");
	run.repo_origin = text("repo_origin");
	run.issue_number = row.at("issue_number").get<std::int64_t>();
	run.issue_title = text("issue_title");
	run.issue_url = text("issue_url");
	run.label = text("label");
	run.actor = text("actor");
	run.issue_author = text("issue_author");
	run.issue_body_sha256 = org::text_of(row, "issue_body_sha256");
	run.project_code = org::text_of(row, "project_code");
	run.repo_path = text("repo_path");
	run.branch = text("branch");
	run.status = text("status");
	run.delegation_run_id = org::text_of(row, "delegation_run_id");
	run.local_pr_id = org::text_of(row, "local_pr_id");
	run.github_pr_url = org::text_of(row, "github_pr_url");
	run.detail = org::text_of(row, "detail");
	run.created_at = row.at("created_at").get<std::int64_t>();
	run.updated_at = row.at("updated_at").get<std::int64_t>();
	return run;
}

std::optional<Run> run_where(org::Tx& tx, const std::string& where, const std::vector<Json>& params) {
	const auto row = tx.first("SELECT * FROM github_issue_runs WHERE " + where, params);
	return row ? std::optional(run_from(*row)) : std::nullopt;
}

constexpr const char* kByIssue = "repo_origin = ? AND issue_number = ? AND label = ?";

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "github_issue_runs",
		"CREATE TABLE github_issue_runs(id TEXT PRIMARY KEY,repo_origin TEXT NOT NULL COLLATE NOCASE,issue_number INTEGER NOT NULL,issue_title TEXT NOT NULL,issue_url TEXT NOT NULL,"
		"label TEXT NOT NULL,actor TEXT NOT NULL,project_code TEXT,repo_path TEXT NOT NULL,branch TEXT NOT NULL,status TEXT NOT NULL,delegation_run_id TEXT,local_pr_id TEXT,"
		"github_pr_url TEXT,detail TEXT,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,issue_author TEXT NOT NULL DEFAULT '',issue_body_sha256 TEXT);"
		"CREATE UNIQUE INDEX idx_github_issue_runs_issue ON github_issue_runs(repo_origin, issue_number, label);"
		"CREATE INDEX idx_github_issue_runs_status ON github_issue_runs(status)");
	org::ensure_table(db, "github_event_deliveries", "CREATE TABLE github_event_deliveries(delivery_id TEXT PRIMARY KEY,event TEXT NOT NULL,received_at INTEGER NOT NULL)");
	org::ensure_table(db, "github_actors",
		"CREATE TABLE github_actors(login TEXT PRIMARY KEY COLLATE NOCASE,display_login TEXT NOT NULL,last_kind TEXT NOT NULL,last_repo TEXT NOT NULL,last_issue_number INTEGER NOT NULL,"
		"seen_count INTEGER NOT NULL DEFAULT 1,first_seen_at INTEGER NOT NULL,last_seen_at INTEGER NOT NULL);"
		"CREATE INDEX idx_github_actors_last_seen ON github_actors(last_seen_at)");
}

Store::Store(lapilli::sqlite::Database db, org::Clock clock) : store_(std::move(db), kIntegers), clock_(std::move(clock)) {}

std::optional<Run> Store::create(const Trigger& trigger, const projects::ProjectCodeRow& project) {
	return store_.write([&](org::Tx& tx) -> std::optional<Run> {
		if (run_where(tx, kByIssue, {trigger.repo_origin, trigger.issue_number, trigger.label})) return std::nullopt;
		const auto id = clock_.new_uuid();
		const auto now = clock_.now_ms();
		tx.exec("INSERT INTO github_issue_runs(id, repo_origin, issue_number, issue_title, issue_url, label, actor, issue_author, issue_body_sha256, project_code, repo_path, branch, "
				"status, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'queued', ?, ?)",
			{id, trigger.repo_origin, trigger.issue_number, trigger.issue_title, trigger.issue_url, trigger.label, trigger.actor, trigger.issue_author, body_sha256(trigger.issue_body),
				project.code, project.repo_path, branch_name(trigger.issue_number, trigger.issue_title), now, now});
		return run_where(tx, "id = ?", {id});
	});
}

std::optional<Run> Store::find(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return run_where(tx, "id = ?", {id}); });
}

std::optional<Run> Store::find_by_issue(const std::string& repo_origin, std::int64_t issue_number, const std::string& label) {
	return store_.read([&](org::Tx& tx) { return run_where(tx, kByIssue, {repo_origin, issue_number, label}); });
}

std::vector<Run> Store::list(const std::vector<std::string>& statuses, std::int64_t limit) {
	std::string where;
	std::vector<Json> params;
	for (const auto& status : statuses) {
		where += where.empty() ? "WHERE status IN (?" : ", ?";
		params.emplace_back(status);
	}
	params.emplace_back(std::clamp<std::int64_t>(limit, 1, 1000));
	std::vector<Run> out;
	const auto rows = store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM github_issue_runs " + where + (where.empty() ? "" : ") ") + "ORDER BY created_at DESC LIMIT ?", params); });
	for (const auto& row : rows) out.push_back(run_from(row));
	return out;
}

std::optional<Run> Store::update(const std::string& id, const std::string& expected, const RunPatch& patch) {
	std::string sets;
	std::vector<Json> values;
	const auto set = [&](const char* column, Json value) {
		sets += std::string(column) + " = ?, ";
		values.push_back(std::move(value));
	};
	if (patch.status) set("status", *patch.status);
	if (patch.delegation_run_id) set("delegation_run_id", *patch.delegation_run_id);
	if (patch.local_pr_id) set("local_pr_id", *patch.local_pr_id);
	if (patch.github_pr_url) set("github_pr_url", *patch.github_pr_url);
	if (patch.detail) set("detail", org::or_null(*patch.detail));
	values.emplace_back(clock_.now_ms());
	values.emplace_back(id);
	if (!expected.empty()) values.emplace_back(expected);
	return store_.write([&](org::Tx& tx) -> std::optional<Run> {
		if (tx.exec("UPDATE github_issue_runs SET " + sets + "updated_at = ? WHERE id = ?" + (expected.empty() ? "" : " AND status = ?"), values) == 0) return std::nullopt;
		return run_where(tx, "id = ?", {id});
	});
}

bool Store::remove(const std::string& id) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM github_issue_runs WHERE id = ?", {id}); }) > 0;
}

bool Store::mark_delivery(const std::string& delivery_id, const std::string& event) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO github_event_deliveries(delivery_id, event, received_at) VALUES (?, ?, ?) ON CONFLICT(delivery_id) DO NOTHING", {delivery_id, event, clock_.now_ms()});
	}) > 0;
}

std::int64_t Store::prune_deliveries(std::int64_t older_than_ms) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM github_event_deliveries WHERE received_at < ?", {clock_.now_ms() - older_than_ms}); });
}

void Store::touch_actor(const std::string& login, const char* kind, const std::string& repo_origin, std::int64_t issue_number) {
	const auto display = lapilli::text::js_trim(login);
	if (display.empty()) return;
	const auto now = clock_.now_ms();
	store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO github_actors(login, display_login, last_kind, last_repo, last_issue_number, seen_count, first_seen_at, last_seen_at) VALUES (?, ?, ?, ?, ?, 1, ?, ?) "
					   "ON CONFLICT(login) DO UPDATE SET display_login = excluded.display_login, last_kind = excluded.last_kind, last_repo = excluded.last_repo, "
					   "last_issue_number = excluded.last_issue_number, seen_count = github_actors.seen_count + 1, last_seen_at = excluded.last_seen_at",
			{lapilli::text::ascii_lower(display), display, kind, repo_origin, issue_number, now, now});
	});
}

} // namespace concordia::github_issues
