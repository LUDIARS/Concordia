// Domain: project-code-registry
#include "projects/registry.hpp"

#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <set>

namespace concordia::projects {

using lapilli::sqlite::Statement;

namespace {

//TS 版の移行 71 の CREATE に、89・91・97・99・100・103・108・109・135 が足した列を同じ順・同じ定義で並べたもの
constexpr const char* kCreateProjectCodes = R"SQL(
CREATE TABLE project_codes (
  code        TEXT PRIMARY KEY COLLATE BINARY,
  project     TEXT NOT NULL COLLATE NOCASE UNIQUE,
  repo_path   TEXT NOT NULL COLLATE NOCASE UNIQUE,
  repo_origin TEXT COLLATE NOCASE UNIQUE,
  added_by    TEXT NOT NULL,
  created_at  INTEGER NOT NULL,
  updated_at  INTEGER NOT NULL,
  github_issue_workflow INTEGER NOT NULL DEFAULT 0,
  domain_review INTEGER NOT NULL DEFAULT 0,
  ddd_enabled INTEGER NOT NULL DEFAULT 0 CHECK (ddd_enabled IN (0, 1)),
  contract_enabled INTEGER NOT NULL DEFAULT 0 CHECK (contract_enabled IN (0, 1)),
  tests_required INTEGER NOT NULL DEFAULT 0 CHECK (tests_required IN (0, 1)),
  ontime_tests_required INTEGER NOT NULL DEFAULT 0 CHECK (ontime_tests_required IN (0, 1)),
  deploy_notify TEXT NOT NULL DEFAULT '[]',
  revisor_workflow TEXT CHECK (revisor_workflow IN ('revisor', 'github') OR revisor_workflow IS NULL),
  deploy_notification TEXT,
  release_notification TEXT,
  conflux_flow INTEGER NOT NULL DEFAULT 0 CHECK(conflux_flow IN (0, 1)),
  public_issues INTEGER NOT NULL DEFAULT 0
)
)SQL";

//TS 版の移行 133
constexpr const char* kCreateRenames = R"SQL(
CREATE TABLE project_code_renames (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  from_code  TEXT NOT NULL COLLATE BINARY,
  to_code    TEXT NOT NULL COLLATE BINARY,
  renamed_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_project_code_renames_to ON project_code_renames(to_code);
)SQL";

const std::vector<std::string> kRequiredProjectCodes = {
	"code", "project", "repo_path", "repo_origin", "added_by", "created_at", "updated_at", "github_issue_workflow",
	"domain_review", "ddd_enabled", "contract_enabled", "tests_required", "ontime_tests_required", "deploy_notify",
	"revisor_workflow", "deploy_notification", "release_notification", "conflux_flow",
};

const std::vector<std::string> kRequiredRenames = {"id", "from_code", "to_code", "renamed_at"};

void ensure_table(lapilli::sqlite::Database& db, const char* table, const char* create, const std::vector<std::string>& required) {
	const auto columns = db.table_columns(table);
	if (columns.empty()) {
		db.exec(create);
		return;
	}
	std::string missing;
	for (const auto& name : required) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
	}
	if (!missing.empty()) {
		throw ProjectCodesSchemaError(std::string(table) + " lacks columns: " + missing + " (apply the TS migrations first)");
	}
}

//TS 版の `row.x === 1`: 数の 1 だけが真
std::string is_one(const char* column) {
	return std::string("(typeof(") + column + ") IN ('integer', 'real') AND " + column + " = 1)";
}

std::string select_columns(bool has_public_issues) {
	return std::string("SELECT code, project, repo_path, repo_origin, ") + is_one("domain_review") + ", " + is_one("ddd_enabled") + ", " +
		is_one("contract_enabled") + ", " + is_one("tests_required") + ", " + is_one("ontime_tests_required") + ", " +
		is_one("conflux_flow") + ", deploy_notify, deploy_notification, release_notification, revisor_workflow, " +
		is_one("github_issue_workflow") + ", " + (has_public_issues ? is_one("public_issues") : std::string("0")) +
		", added_by, created_at, updated_at FROM project_codes";
}

ProjectCodeRow read_row(const Statement& s) {
	ProjectCodeRow row;
	row.code = s.column_text(0);
	row.project = s.column_text(1);
	row.repo_path = s.column_text(2);
	row.repo_origin = s.column_optional<std::string>(3);
	row.domain_review = s.column_int64(4) != 0;
	row.ddd_enabled = s.column_int64(5) != 0;
	row.contract_enabled = s.column_int64(6) != 0;
	row.tests_required = s.column_int64(7) != 0;
	row.ontime_tests_required = s.column_int64(8) != 0;
	row.conflux_flow = s.column_int64(9) != 0;
	row.deploy_notify = s.column_text(10);
	row.deploy_notification = s.column_optional<std::string>(11);
	row.release_notification = s.column_optional<std::string>(12);
	row.revisor_workflow = s.column_optional<std::string>(13);
	row.github_issue_workflow = s.column_int64(14) != 0;
	row.public_issues = s.column_int64(15) != 0;
	row.added_by = s.column_text(16);
	row.created_at = s.column_int64(17);
	row.updated_at = s.column_int64(18);
	return row;
}

//TS: value.slice(0, value.lastIndexOf("/"))。/ が無ければ lastIndexOf は -1 で、最後の 1 文字を落とした値になる
std::string parent_of(const std::string& value) {
	const auto at = value.rfind('/');
	if (at == std::string::npos) return lapilli::text::js_slice(value, 0, -1);
	return value.substr(0, at);
}

std::string base_of(const std::string& value) {
	const auto at = value.rfind('/');
	return at == std::string::npos ? value : value.substr(at + 1);
}

} // namespace

std::string canonical_separators(std::string_view value) {
	std::string out(value);
	std::replace(out.begin(), out.end(), '\\', '/');
	while (!out.empty() && out.back() == '/') out.pop_back();
	return out;
}

std::string normalize_repo_path(std::string_view value) {
	return lapilli::text::ascii_lower(canonical_separators(value));
}

void ensure_project_codes_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	ensure_table(db, "project_codes", kCreateProjectCodes, kRequiredProjectCodes);
	ensure_table(db, "project_code_renames", kCreateRenames, kRequiredRenames);
	tx.commit();
}

std::map<std::string, std::vector<std::string>> renamed_from_by_code(const std::vector<ProjectCodeRename>& renames,
	const std::vector<std::string>& registered) {
	std::vector<ProjectCodeRename> ordered = renames;
	std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return b.renamed_at < a.renamed_at; });
	const std::set<std::string> registered_set(registered.begin(), registered.end());
	std::map<std::string, std::vector<std::string>> result;
	for (const auto& code : registered) {
		if (result.count(code)) continue;
		std::vector<std::string> chain;
		std::set<std::string> seen{code};
		std::string current = code;
		for (;;) {
			const auto step = std::find_if(ordered.begin(), ordered.end(),
				[&](const ProjectCodeRename& rename) { return rename.to_code == current && !seen.count(rename.from_code); });
			if (step == ordered.end()) break;
			seen.insert(step->from_code);
			if (!registered_set.count(step->from_code)) chain.push_back(step->from_code);
			current = step->from_code;
		}
		if (!chain.empty()) result.emplace(code, std::move(chain));
	}
	return result;
}

ProjectCodesRepository::ProjectCodesRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::vector<ProjectCodeRow> ProjectCodesRepository::query_rows(const std::string& where, const std::vector<std::string>& params) const {
	const std::lock_guard lock(mutex_);
	return query_rows_locked(where, params);
}

std::vector<ProjectCodeRow> ProjectCodesRepository::query_rows_locked(const std::string& where, const std::vector<std::string>& params) const {
	//public_issues は TS 版の移行 135 が足す列。無い DB (C++ 版が作った表) では 0
	const auto columns = db_.table_columns("project_codes");
	const bool has_public_issues = std::find(columns.begin(), columns.end(), "public_issues") != columns.end();
	auto stmt = db_.prepare(select_columns(has_public_issues) + where + " ORDER BY code");
	for (std::size_t i = 0; i < params.size(); ++i) stmt.bind(static_cast<int>(i + 1), params[i]);
	std::vector<ProjectCodeRow> rows;
	stmt.for_each([&rows](const Statement& s) { rows.push_back(read_row(s)); });
	return rows;
}

std::vector<ProjectCodeRow> ProjectCodesRepository::list() const {
	return query_rows("", {});
}

std::optional<ProjectCodeRow> ProjectCodesRepository::find_by_code(const std::string& code) const {
	//code は BINARY の主キー (TS 版の rows.find(row.code === code) と同じく大小を区別する)
	auto rows = query_rows(" WHERE code = ?", {code});
	if (rows.empty()) return std::nullopt;
	return std::move(rows.front());
}

std::optional<ProjectCodeRow> ProjectCodesRepository::find_by_repo_origin(const std::string& repo_origin) const {
	const std::string target = lapilli::text::ascii_lower(shared::normalize_repo_origin(repo_origin));
	if (target.empty()) return std::nullopt;
	for (auto& row : list()) {
		if (lapilli::text::ascii_lower(shared::normalize_repo_origin(row.repo_origin.value_or(""))) == target) return std::move(row);
	}
	return std::nullopt;
}

std::optional<ProjectCodeRow> ProjectCodesRepository::find_by_repo_path(const std::string& repo_path) const {
	const std::string target = normalize_repo_path(repo_path);
	if (target.empty()) return std::nullopt;
	auto rows = list();
	for (auto& row : rows) {
		if (normalize_repo_path(row.repo_path) == target) return std::move(row);
	}
	for (auto& row : rows) {
		if (target.rfind(normalize_repo_path(row.repo_path) + "/", 0) == 0) return std::move(row);
	}
	const std::string parent = parent_of(target);
	const std::string base = base_of(target);
	for (auto& row : rows) {
		const std::string row_path = normalize_repo_path(row.repo_path);
		const std::string row_base = base_of(row_path);
		if (parent_of(row_path) == parent && !row_base.empty() && base.rfind(row_base + "-", 0) == 0) return std::move(row);
	}
	return std::nullopt;
}

std::vector<ProjectCodeRename> ProjectCodesRepository::renames() const {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT from_code, to_code, renamed_at FROM project_code_renames ORDER BY id");
	std::vector<ProjectCodeRename> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(ProjectCodeRename{s.column_text(0), s.column_text(1), s.column_int64(2)}); });
	return out;
}

std::map<std::string, std::vector<std::string>> ProjectCodesRepository::renamed_from() const {
	std::vector<std::string> codes;
	for (const auto& row : list()) codes.push_back(row.code);
	return renamed_from_by_code(renames(), codes);
}

} // namespace concordia::projects
