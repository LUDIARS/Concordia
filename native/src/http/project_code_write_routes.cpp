// Domain: http-interface
#include "http/project_code_write_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "pr/normalize.hpp"
#include "pr/submission.hpp"
#include "projects/views.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <filesystem>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kPrefix = "/v1/project-codes";
constexpr std::size_t kBodyLimit = 256 * 1024;
//Revisor の上限と同じ
constexpr std::size_t kMaxTestCases = 32;

bool is_alnum(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

//^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$
bool is_project_name(std::string_view text) {
	return !text.empty() && text.size() <= 64 && is_alnum(text.front()) &&
		std::all_of(text.begin(), text.end(), [](char c) { return is_alnum(c) || c == '.' || c == '_' || c == '-'; });
}

//Revisor の SAFE_COMMAND_PART と同じ: シェルの展開に使われうる文字を入口で止める
bool is_safe_command_part(std::string_view text) { return text.find_first_of(std::string_view("\0\r\n\"&|<>^%!", 11)) == std::string_view::npos; }

//リポジトリの中の相対の道か (^(?:[A-Za-z]:|[\\/]) で始まらず、区切った部分に .. が無い)
bool is_repository_relative(const std::string& cwd) {
	if (cwd.empty() || cwd.front() == '/' || cwd.front() == '\\') return cwd.empty();
	if (cwd.size() >= 2 && cwd[1] == ':' && ((cwd[0] >= 'A' && cwd[0] <= 'Z') || (cwd[0] >= 'a' && cwd[0] <= 'z'))) return false;
	std::size_t start = 0;
	while (start <= cwd.size()) {
		const auto end = std::min(cwd.find_first_of("/\\", start), cwd.size());
		if (cwd.compare(start, end - start, "..") == 0) return false;
		start = end + 1;
	}
	return true;
}

zod::StringType code_type() { return zod::string().trim().regex(projects::is_project_code_syntax); }
zod::StringType path_type() { return zod::string().trim().min(1).max(1000); }

zod::Type origin_type() {
	return path_type().refine([](const Json& value) { return projects::owner_repo_from_origin(value.get<std::string>()).has_value(); },
		"GitHub repository URL without credentials required");
}

const zod::Type& register_schema() {
	static const zod::Type kSchema = zod::object({{"code", code_type()}, {"repo_path", path_type()}, {"project", zod::string().trim().regex(is_project_name).optional()},
		{"repo_origin", origin_type().optional()}, {"added_by", zod::string().trim().min(1).max(200).default_value("api")}}).strict();
	return kSchema;
}

const zod::Type& update_schema() {
	static const zod::Type kPreference = zod::object({{"enabled", zod::boolean()}, {"hq", zod::boolean()},
		{"subsidiary_scope", zod::enumeration({"none", "operating", "all", "selected"})},
		{"subsidiary_ids", zod::array(zod::string().trim().min(1).max(200), std::nullopt, 200).default_value(Json::array())}}).strict();
	static const zod::Type kSchema = zod::object({{"code", code_type().optional()}, {"project", zod::string().trim().regex(is_project_name).optional()},
		{"repo_path", path_type().optional()}, {"repo_origin", origin_type().nullable().optional()}, {"domain_review", zod::boolean().optional()},
		{"ddd_enabled", zod::boolean().optional()}, {"contract_enabled", zod::boolean().optional()}, {"tests_required", zod::boolean().optional()},
		{"ontime_tests_required", zod::boolean().optional()}, {"conflux_flow", zod::boolean().optional()},
		{"deploy_notify", zod::array(zod::object({{"kind", zod::enumeration({"discord", "slack", "cc-channel"})}, {"target", zod::string().trim().max(200)}}).strict(),
			std::nullopt, 50).optional()},
		{"deploy_notification", kPreference.optional()}, {"release_notification", kPreference.optional()}}).strict();
	return kSchema;
}

const zod::Type& test_case_schema() {
	const auto safe = [](std::size_t max) { return zod::string().max(max).regex(is_safe_command_part); };
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(100)}, {"command", safe(260).trim().min(1)},
		{"args", zod::array(safe(1000), std::nullopt, 64).default_value(Json::array())},
		{"cwd", path_type().refine([](const Json& value) { return is_repository_relative(value.get<std::string>()); }, "cwd must stay inside the repository")
			.default_value(".")},
		{"timeout_ms", zod::number().integer().min(1000).max(60 * 60000).default_value(10 * 60000)},
		{"kinds", zod::array(zod::enumeration({"code", "docs", "test", "config", "infra", "asset", "generated"}), 1, 7).nullable().default_value(nullptr)},
		{"runtime", zod::boolean().default_value(false)}, {"always", zod::boolean().default_value(false)}}).strict();
	return kSchema;
}

const zod::Type& enabled_schema() {
	static const zod::Type kSchema = zod::object({{"enabled", zod::boolean()}}).strict();
	return kSchema;
}

const zod::Type& workflow_schema() {
	static const zod::Type kSchema = zod::object({{"workflow", zod::enumeration({"revisor", "github"})}}).strict();
	return kSchema;
}

ServerResponse detailed(const char* error, const zod::Outcome& outcome) {
	return json_response(400, Json{{"error", error}, {"detail", outcome.flatten()}});
}

ServerResponse conflict(const projects::ProjectCodeConflict& error) {
	return json_response(409, Json{{"error", "project_code_conflict"}, {"field", error.field()}});
}

std::string base_name(const std::string& path) {
	const auto at = path.find_last_of("/\\");
	return at == std::string::npos ? path : path.substr(at + 1);
}

struct Inspected {
	std::optional<checkouts::RepoContext> repo;
	const char* error = nullptr;
};

//作業の根の中か (git の top で見直す: 根の中の道が外のリポジトリの一部でないことも確かめる)
Inspected inspect(const ProjectCodeWriteDeps& deps, const std::string& repo_path) {
	const auto roots = deps.workspace_roots();
	if (!pr::is_within_workspace(repo_path, roots)) return {std::nullopt, "repository_outside_workspace"};
	std::optional<checkouts::RepoContext> found;
	try {
		found = deps.inspect_repo(repo_path);
	} catch (const std::exception&) {
		return {std::nullopt, "invalid_git_repository"};
	}
	if (!pr::is_within_workspace(found->repo_path, roots)) return {std::nullopt, "repository_outside_workspace"};
	return {std::move(found), nullptr};
}

std::optional<std::string> text_of(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it != body.end() && it->is_string() ? std::optional<std::string>(it->get<std::string>()) : std::nullopt;
}

std::optional<bool> flag_of(const Json& body, const char* name) {
	const auto it = body.find(name);
	return it != body.end() ? std::optional<bool>(it->get<bool>()) : std::nullopt;
}

//origin・プロジェクト名が変わったら、チームと関係会社の割り当てを新しい名前へ引き継ぐ
void follow_rename(org::Store& store, const projects::ProjectCodeRow& before, const projects::ProjectCodeRow& after) {
	const auto lower = [](const std::string& text) { return lapilli::text::ascii_lower(text); };
	const auto from = before.repo_origin.value_or("");
	const auto to = after.repo_origin.value_or("");
	if (!from.empty() && lower(from) != lower(to)) {
		if (to.empty()) org::assign_repo_to_teams(store, from, {});
		else org::move_repo_assignment(store, from, to);
	}
	if (lower(before.project) != lower(after.project)) org::move_project_assignment(store, before.project, after.project);
}

const zod::Type& assignment_schema(bool team) {
	const auto ids = [](const char* name) { return zod::object({{name, zod::array(zod::string().trim().min(1).max(200), std::nullopt, 200)}}).strict(); };
	static const zod::Type kTeams = ids("team_ids");
	static const zod::Type kSubsidiaries = ids("subsidiary_ids");
	return team ? kTeams : kSubsidiaries;
}

ServerResponse assign(const ProjectCodeWriteDeps& deps, const std::string& code, const Json& input, bool team) {
	if (!deps.org) return error_response(503, team ? "team_registry_unavailable" : "subsidiary_registry_unavailable");
	const auto parsed = assignment_schema(team).parse(input);
	if (!parsed.ok()) return error_response(400, team ? "invalid_team_assignment" : "invalid_subsidiary_assignment");
	const auto row = deps.repo->find_by_code(code);
	if (!row) return error_response(404, "project_code_not_found");
	//チームの所属は GitHub の URL で持つので、無い登録には付けられない
	if (team && row->repo_origin.value_or("").empty()) return error_response(400, "repo_origin_required_for_team");
	const char* key = team ? "team_ids" : "subsidiary_ids";
	std::vector<std::string> ids;
	for (const auto& id : parsed.value->at(key)) {
		if (std::find(ids.begin(), ids.end(), id.get<std::string>()) == ids.end()) ids.push_back(id.get<std::string>());
	}
	for (const auto& id : ids) {
		const auto found = team ? org::find_team(*deps.org, id, false) : org::find_subsidiary(*deps.org, id);
		if (!found) return error_response(404, team ? "team_not_found" : "subsidiary_not_found");
	}
	if (team) org::assign_repo_to_teams(*deps.org, *row->repo_origin, ids);
	else org::assign_project_to_subsidiaries(*deps.org, row->project, ids);
	return json_response(200, Json{{"ok", true}, {key, ids}});
}

ServerResponse update_project(const ProjectCodeWriteDeps& deps, const std::string& code, const Json& input) {
	const auto parsed = update_schema().parse(input);
	if (!parsed.ok()) return detailed("invalid_project_code", parsed);
	const auto& body = *parsed.value;
	const auto before = deps.repo->find_by_code(code);
	if (!before) return error_response(404, "project_code_not_found");
	projects::ProjectCodePatch patch;
	for (const auto& [name, target] : {std::pair{"deploy_notification", &patch.deploy_notification}, std::pair{"release_notification", &patch.release_notification}}) {
		const auto it = body.find(name);
		if (it == body.end()) continue;
		//選んだ子会社が在るかを確かめる。登録簿が無ければ確かめられないので受けない
		for (const auto& id : projects::selected_subsidiaries(*it)) {
			if (!deps.org) return error_response(503, "subsidiary_registry_unavailable");
			if (!org::find_subsidiary(*deps.org, id)) return error_response(404, "subsidiary_not_found");
		}
		*target = projects::serialize_notification_preference(*it);
	}
	patch.code = text_of(body, "code");
	patch.project = text_of(body, "project");
	if (body.contains("repo_origin")) patch.repo_origin = text_of(body, "repo_origin");
	patch.domain_review = flag_of(body, "domain_review");
	patch.ddd_enabled = flag_of(body, "ddd_enabled");
	patch.contract_enabled = flag_of(body, "contract_enabled");
	patch.tests_required = flag_of(body, "tests_required");
	patch.ontime_tests_required = flag_of(body, "ontime_tests_required");
	patch.conflux_flow = flag_of(body, "conflux_flow");
	if (body.contains("deploy_notify")) patch.deploy_notify = lapilli::json::stringify(body.at("deploy_notify"));
	if (const auto path = text_of(body, "repo_path")) {
		//登録のときと同じ検査をし、名前と origin は渡されなければ実物から取り直す
		const auto inspected = inspect(deps, *path);
		if (inspected.error) return error_response(400, inspected.error);
		patch.repo_path = inspected.repo->repo_path;
		if (!patch.project) patch.project = base_name(inspected.repo->repo_path);
		if (!patch.repo_origin) patch.repo_origin = inspected.repo->repo_origin;
	}
	try {
		const auto row = deps.repo->update(code, patch, deps.now_ms());
		if (!row) return error_response(404, "project_code_not_found");
		if (deps.org) follow_rename(*deps.org, *before, *row);
		return json_response(200, Json{{"project_code", projects::admin_row_json(*row)}, {"warnings", projects::case_collision_warnings(row->code, deps.repo->list())}});
	} catch (const projects::ProjectCodeConflict& error) {
		return conflict(error);
	}
}

ServerResponse set_flag(const ProjectCodeWriteDeps& deps, const std::string& code, const Json& input, bool issues) {
	const auto parsed = enabled_schema().parse(input);
	if (!parsed.ok()) return error_response(400, issues ? "invalid_public_issues" : "invalid_github_issue_workflow");
	const bool enabled = parsed.value->at("enabled").get<bool>();
	const auto row = deps.repo->find_by_code(code);
	if (!row) return error_response(404, "project_code_not_found");
	if (issues) {
		const auto updated = deps.repo->set_public_issues(code, enabled, deps.now_ms());
		if (!updated) return error_response(404, "project_code_not_found");
		return json_response(200, Json{{"ok", true}, {"public_issues", updated->public_issues}});
	}
	//GitHub の URL が無ければ Issue を引けない。点けられたことにしない
	if (enabled && (!row->repo_origin || row->repo_origin->empty())) return error_response(409, "repo_origin_required");
	const auto updated = deps.repo->set_github_issue_workflow(code, enabled, deps.now_ms());
	if (!updated) return error_response(404, "project_code_not_found");
	return json_response(200, Json{{"ok", true}, {"github_issue_workflow", updated->github_issue_workflow}});
}

//Revisor の登録を引く (写しを使わず毎回読む。古い一覧から書き戻して他の変更を消さない)
struct Resolved {
	std::optional<pr::RepositoryRecord> record;
	std::optional<ServerResponse> rejected;
};

Resolved resolve_record(const ProjectCodeWriteDeps& deps, const projects::ProjectCodeRow& row) {
	std::vector<pr::RepositoryRecord> records;
	try {
		records = deps.revisor->list();
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("revisor repository listing failed: ") + error.what());
		return {std::nullopt, error_response(502, "revisor_unreachable")};
	}
	const auto* record = pr::find_repository_record(records, row);
	if (!record) return {std::nullopt, error_response(409, "revisor_not_registered")};
	return {*record, std::nullopt};
}

//Revisor の失敗の文は返さず、記録にだけ残す
bool saved(const ProjectCodeWriteDeps& deps, const std::function<void()>& save) {
	try {
		save();
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("revisor repository update failed: ") + error.what());
		return false;
	}
	if (deps.revisor_snapshot) deps.revisor_snapshot->invalidate();
	return true;
}

ServerResponse set_workflow(const ProjectCodeWriteDeps& deps, const std::string& code, const Json& input) {
	if (!deps.revisor) return error_response(503, "revisor_unavailable");
	const auto parsed = workflow_schema().parse(input);
	if (!parsed.ok()) return error_response(400, "invalid_revisor_workflow");
	const auto workflow = parsed.value->at("workflow").get<std::string>();
	const auto row = deps.repo->find_by_code(code);
	if (!row) return error_response(404, "project_code_not_found");
	auto resolved = resolve_record(deps, *row);
	if (resolved.rejected) return std::move(*resolved.rejected);
	if (!saved(deps, [&] { deps.revisor->set_workflow(*resolved.record, workflow); })) return error_response(502, "revisor_workflow_update_failed");
	deps.repo->set_revisor_workflow(row->code, workflow, deps.now_ms());
	return json_response(200, Json{{"ok", true}, {"workflow", workflow}});
}

Json test_cases_json(const std::vector<pr::RepositoryTestCase>& cases) {
	Json out = Json::array();
	for (const auto& test_case : cases) out.push_back(test_case.json());
	return out;
}

ServerResponse add_test(const ProjectCodeWriteDeps& deps, const pr::RepositoryRecord& record, const Json& body) {
	const auto name = body.at("name").get<std::string>();
	auto next = record.test_cases;
	if (std::any_of(next.begin(), next.end(), [&](const auto& t) { return t.name == name; })) return error_response(409, "revisor_test_case_exists");
	if (next.size() >= kMaxTestCases) return error_response(409, "revisor_test_case_limit");
	pr::RepositoryTestCase added{name, body.at("command").get<std::string>(), body.at("args").get<std::vector<std::string>>(), body.at("cwd").get<std::string>(),
		body.at("timeout_ms"), std::nullopt, body.at("runtime").get<bool>(), body.at("always").get<bool>()};
	if (!body.at("kinds").is_null()) added.kinds = body.at("kinds").get<std::vector<std::string>>();
	next.push_back(std::move(added));
	if (!saved(deps, [&] { deps.revisor->set_test_cases(record, next); })) return error_response(502, "revisor_test_cases_update_failed");
	return json_response(201, Json{{"ok", true}, {"test_cases", test_cases_json(next)}});
}

ServerResponse remove_test(const ProjectCodeWriteDeps& deps, const pr::RepositoryRecord& record, const std::string& name) {
	auto next = record.test_cases;
	std::erase_if(next, [&](const auto& t) { return t.name == name; });
	if (next.size() == record.test_cases.size()) return error_response(404, "revisor_test_case_not_found");
	//Revisor は登録テストが 0 件の登録を受けない
	if (record.test_cases.size() <= 1) return error_response(409, "revisor_test_case_last");
	if (!saved(deps, [&] { deps.revisor->set_test_cases(record, next); })) return error_response(502, "revisor_test_cases_update_failed");
	return json_response(200, Json{{"ok", true}, {"test_cases", test_cases_json(next)}});
}

ServerResponse revisor_tests(const ProjectCodeWriteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (!deps.revisor) return error_response(503, "revisor_unavailable");
	std::optional<Json> input;
	if (request.method == "POST") {
		const auto parsed = test_case_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return detailed("invalid_revisor_test_case", parsed);
		input = *parsed.value;
	}
	const auto row = deps.repo->find_by_code(parts[0]);
	if (!row) return error_response(404, "project_code_not_found");
	auto resolved = resolve_record(deps, *row);
	if (resolved.rejected) return std::move(*resolved.rejected);
	const auto& record = *resolved.record;
	if (input) return add_test(deps, record, *input);
	if (request.method == "DELETE") return remove_test(deps, record, parts[2]);
	return json_response(200, Json{{"repository", record.repository}, {"test_cases", test_cases_json(record.test_cases)}});
}

std::optional<ServerResponse> dispatch(const ProjectCodeWriteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto body = [&request] { return zod::read_body(request, kBodyLimit); };
	const auto& method = request.method;
	if (parts.empty()) return method == "POST" ? std::optional(register_project_code(deps, body())) : std::nullopt;
	const auto& code = parts[0];
	if (parts.size() == 1) {
		if (method == "PATCH") return update_project(deps, code, body());
		if (method != "DELETE") return std::nullopt;
		const auto current = deps.repo->find_by_code(code);
		if (!current || !deps.repo->remove(current->code)) return error_response(404, "project_code_not_found");
		if (deps.org) {
			if (!current->repo_origin.value_or("").empty()) org::assign_repo_to_teams(*deps.org, *current->repo_origin, {});
			org::assign_project_to_subsidiaries(*deps.org, current->project, {});
		}
		return json_response(200, Json{{"ok", true}});
	}
	if (parts[1] == "revisor-tests") {
		const bool matches = (parts.size() == 2 && (is_read(request) || method == "POST")) || (parts.size() == 3 && method == "DELETE");
		return matches ? std::optional(revisor_tests(deps, request, parts)) : std::nullopt;
	}
	if (parts.size() != 2 || method != "PUT") return std::nullopt;
	if (parts[1] == "team" || parts[1] == "subsidiary") return assign(deps, code, body(), parts[1] == "team");
	if (parts[1] == "revisor-workflow") return set_workflow(deps, code, body());
	if (parts[1] == "github-issue-workflow") return set_flag(deps, code, body(), false);
	if (parts[1] == "public-issues") return set_flag(deps, code, body(), true);
	return std::nullopt;
}

} // namespace

bool project_codes_need_lane(const ServerRequest& request) {
	const auto rest = path_below(request.path, kPrefix);
	if (!rest) return false;
	return !is_read(request) || *rest == "admin" || request.path.ends_with("/revisor-tests");
}

ServerResponse register_project_code(const ProjectCodeWriteDeps& deps, const Json& input) {
	const auto parsed = register_schema().parse(input);
	if (!parsed.ok()) return detailed("invalid_project_code", parsed);
	const auto& body = *parsed.value;
	const auto inspected = inspect(deps, body.at("repo_path").get<std::string>());
	if (inspected.error) return error_response(400, inspected.error);
	const auto& repo = *inspected.repo;
	projects::ProjectCodeRegistration registration{body.at("code").get<std::string>(), text_of(body, "project").value_or(base_name(repo.repo_path)), repo.repo_path,
		text_of(body, "repo_origin"), body.at("added_by").get<std::string>()};
	if (!registration.repo_origin) registration.repo_origin = repo.repo_origin;
	try {
		const auto result = deps.repo->register_project(registration, deps.now_ms());
		const auto repository = shared::normalize_repo_origin(result.row.repo_origin.value_or(""));
		if (result.created && deps.arm_project_notice && pr::is_owner_repo(repository)) {
			deps.arm_project_notice({repository, result.row.code, result.row.project, "https://github.com/" + repository});
		}
		return json_response(result.created ? 201 : 200, Json{{"project_code", projects::response_row_json(result.row)}, {"created", result.created},
			{"warnings", projects::case_collision_warnings(result.row.code, deps.repo->list())}});
	} catch (const projects::ProjectCodeConflict& error) {
		return conflict(error);
	}
}

std::optional<ServerResponse> handle_project_code_write(const ProjectCodeWriteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kPrefix);
	if (!rest) return std::nullopt;
	const auto parts = path_segments(*rest);
	const bool read = is_read(request);
	if (read && !(parts.size() == 2 && parts[1] == "revisor-tests")) return std::nullopt;
	if (!read) {
		if (auto rejected = admin_rejection(request, context)) return rejected;
		if (!deps.enabled) return error_response(503, "project_codes_write_disabled");
	}
	if (!deps.repo) return error_response(503, "project_codes_unavailable");
	try {
		if (auto response = dispatch(deps, request, parts)) return response;
		return error_response(404, "not_found");
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("project code write failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
