// Domain: project-code-registry
// project code の登録簿の書き込み (TS 版 ProjectCodesRepo の register・update・remove・set* と seedDomainReview の写し。計画の決定 54)
#include "projects/registry.hpp"
#include "projects/views.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>

namespace concordia::projects {

namespace {

//TS 版 ownerFromOrigin: GitHub の URL か OWNER/NAME から owner を小文字で
std::optional<std::string> owner_from_origin(const std::optional<std::string>& origin) {
	const auto value = lapilli::text::js_trim(origin.value_or(""));
	if (value.empty()) return std::nullopt;
	auto full = owner_repo_from_origin(value);
	if (!full) full = owner_repo_from_origin("https://github.com/" + value);
	if (!full) return std::nullopt;
	return lapilli::text::ascii_lower(full->substr(0, full->find('/')));
}

std::string normalize_optional(const std::optional<std::string>& value) { return lapilli::text::ascii_lower(lapilli::text::js_trim(value.value_or(""))); }

bool same_registration(const ProjectCodeRow& row, const ProjectCodeRegistration& input) {
	return lapilli::text::ascii_lower(row.project) == lapilli::text::ascii_lower(input.project) &&
		normalize_repo_path(row.repo_path) == normalize_repo_path(input.repo_path) && normalize_optional(row.repo_origin) == normalize_optional(input.repo_origin);
}

void bind_text(lapilli::sqlite::Statement& stmt, int index, const std::optional<std::string>& value) {
	if (value) stmt.bind_text(index, *value);
	else stmt.bind_null(index);
}

void bind_flag(lapilli::sqlite::Statement& stmt, int index, const std::optional<bool>& value) {
	if (value) stmt.bind_int64(index, *value ? 1 : 0);
	else stmt.bind_null(index);
}

} // namespace

bool seed_domain_review(const std::string& project, const std::optional<std::string>& repo_origin) {
	static constexpr std::array<std::string_view, 6> kNotProducts{"ars", "castra", "ludiars", "infra", "aiformat", "all-in-onetest"};
	const auto owner = owner_from_origin(repo_origin);
	if (!owner || (*owner != "ludiars" && *owner != "melpot")) return false;
	const auto name = lapilli::text::ascii_lower(lapilli::text::js_trim(project));
	return std::find(kNotProducts.begin(), kNotProducts.end(), name) == kNotProducts.end();
}

std::optional<ProjectCodeRow> ProjectCodesRepository::read_locked(const std::string& code) const {
	auto rows = query_rows_locked(" WHERE code = ?", {code});
	if (rows.empty()) return std::nullopt;
	return std::move(rows.front());
}

void ProjectCodesRepository::assert_unclaimed_locked(const char* field, const std::string& value, const std::string& exclude_code) {
	//field は呼ぶ側の決まった名前だけ (値は bind で渡す)
	auto stmt = db_.prepare(std::string("SELECT 1 FROM project_codes WHERE ") + field + " = ? AND code <> ? LIMIT 1");
	stmt.bind_all(value, exclude_code);
	if (stmt.first([](const lapilli::sqlite::Statement&) { return true; })) throw ProjectCodeConflict(field);
}

ProjectCodesRepository::Registered ProjectCodesRepository::register_project(const ProjectCodeRegistration& input, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	const auto repo_path = canonical_separators(input.repo_path);
	lapilli::sqlite::Transaction tx(db_);
	if (auto existing = read_locked(input.code)) {
		if (same_registration(*existing, input)) return {std::move(*existing), false};
		throw ProjectCodeConflict("code");
	}
	const auto origin = input.repo_origin && !input.repo_origin->empty() ? input.repo_origin : std::nullopt;
	assert_unclaimed_locked("project", input.project, "");
	assert_unclaimed_locked("repo_path", repo_path, "");
	if (origin) assert_unclaimed_locked("repo_origin", *origin, "");
	auto insert = db_.prepare("INSERT INTO project_codes(code, project, repo_path, repo_origin, domain_review, added_by, created_at, updated_at) "
							  "VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
	insert.bind_text(1, input.code);
	insert.bind_text(2, input.project);
	insert.bind_text(3, repo_path);
	bind_text(insert, 4, input.repo_origin);
	insert.bind_int64(5, seed_domain_review(input.project, input.repo_origin) ? 1 : 0);
	insert.bind_text(6, input.added_by);
	insert.bind_int64(7, now_ms);
	insert.bind_int64(8, now_ms);
	insert.run();
	auto row = read_locked(input.code);
	tx.commit();
	return {std::move(row.value()), true};
}

std::optional<ProjectCodeRow> ProjectCodesRepository::update(const std::string& code, const ProjectCodePatch& patch, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto existing = read_locked(code);
	if (!existing) return std::nullopt;
	const auto next_code = patch.code.value_or(existing->code);
	const auto next_project = patch.project.value_or(existing->project);
	const auto next_path = patch.repo_path ? canonical_separators(*patch.repo_path) : existing->repo_path;
	const auto next_origin = patch.repo_origin ? *patch.repo_origin : existing->repo_origin;
	if (next_code != existing->code && read_locked(next_code)) throw ProjectCodeConflict("code");
	assert_unclaimed_locked("project", next_project, existing->code);
	assert_unclaimed_locked("repo_path", next_path, existing->code);
	if (next_origin && !next_origin->empty()) assert_unclaimed_locked("repo_origin", *next_origin, existing->code);
	//渡されなかった項目は今の列の値のまま (真偽に丸めて書き戻さない)
	auto stmt = db_.prepare("UPDATE project_codes SET code = ?1, project = ?2, repo_path = ?3, repo_origin = ?4, domain_review = COALESCE(?5, domain_review), "
							"ddd_enabled = COALESCE(?6, ddd_enabled), contract_enabled = COALESCE(?7, contract_enabled), "
							"tests_required = COALESCE(?8, tests_required), ontime_tests_required = COALESCE(?9, ontime_tests_required), "
							"conflux_flow = COALESCE(?10, conflux_flow), deploy_notify = COALESCE(?11, deploy_notify), "
							"deploy_notification = COALESCE(?12, deploy_notification), release_notification = COALESCE(?13, release_notification), "
							"updated_at = ?14 WHERE code = ?15");
	stmt.bind_text(1, next_code);
	stmt.bind_text(2, next_project);
	stmt.bind_text(3, next_path);
	bind_text(stmt, 4, next_origin);
	bind_flag(stmt, 5, patch.domain_review);
	bind_flag(stmt, 6, patch.ddd_enabled);
	bind_flag(stmt, 7, patch.contract_enabled);
	bind_flag(stmt, 8, patch.tests_required);
	bind_flag(stmt, 9, patch.ontime_tests_required);
	bind_flag(stmt, 10, patch.conflux_flow);
	bind_text(stmt, 11, patch.deploy_notify);
	bind_text(stmt, 12, patch.deploy_notification);
	bind_text(stmt, 13, patch.release_notification);
	stmt.bind_int64(14, now_ms);
	stmt.bind_text(15, existing->code);
	stmt.run();
	if (next_code != existing->code) {
		auto rename = db_.prepare("INSERT INTO project_code_renames(from_code, to_code, renamed_at) VALUES (?, ?, ?)");
		rename.bind_all(existing->code, next_code, now_ms);
		rename.run();
	}
	auto row = read_locked(next_code);
	tx.commit();
	return row;
}

bool ProjectCodesRepository::remove(const std::string& code) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM project_codes WHERE code = ?");
	stmt.bind_all(code);
	return stmt.run().changes > 0;
}

std::optional<ProjectCodeRow> ProjectCodesRepository::set_column(const char* column, const std::optional<std::string>& text, std::int64_t number,
	const std::string& code, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string("UPDATE project_codes SET ") + column + " = ?, updated_at = ? WHERE code = ?");
	if (text) stmt.bind_text(1, *text);
	else if (number < 0) stmt.bind_null(1);
	else stmt.bind_int64(1, number);
	stmt.bind_int64(2, now_ms);
	stmt.bind_text(3, code);
	if (stmt.run().changes == 0) return std::nullopt;
	return read_locked(code);
}

std::optional<ProjectCodeRow> ProjectCodesRepository::set_github_issue_workflow(const std::string& code, bool enabled, std::int64_t now_ms) {
	return set_column("github_issue_workflow", std::nullopt, enabled ? 1 : 0, code, now_ms);
}

std::optional<ProjectCodeRow> ProjectCodesRepository::set_revisor_workflow(const std::string& code, const std::optional<std::string>& workflow,
	std::int64_t now_ms) {
	return set_column("revisor_workflow", workflow, -1, code, now_ms);
}

std::optional<ProjectCodeRow> ProjectCodesRepository::set_public_issues(const std::string& code, bool enabled, std::int64_t now_ms) {
	return set_column("public_issues", std::nullopt, enabled ? 1 : 0, code, now_ms);
}

} // namespace concordia::projects
