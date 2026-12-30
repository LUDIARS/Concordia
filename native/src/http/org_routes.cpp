// Domain: http-interface
#include "http/org_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/team_discord_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 512 * 1024;
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

bool is_lower_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
bool is_alnum(char c) { return is_lower_alnum(c) || (c >= 'A' && c <= 'Z'); }

//^[a-z0-9]+(?:-[a-z0-9]+)*$
bool is_slug(std::string_view text) {
	if (text.empty() || text.front() == '-' || text.back() == '-' || text.find("--") != std::string_view::npos) return false;
	return std::all_of(text.begin(), text.end(), [](char c) { return is_lower_alnum(c) || c == '-'; });
}

//^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$
bool is_project_name(std::string_view text) {
	return !text.empty() && text.size() <= 64 && is_alnum(text.front()) &&
		std::all_of(text.begin(), text.end(), [](char c) { return is_alnum(c) || c == '.' || c == '_' || c == '-'; });
}

//^[A-Za-z0-9_-]+$
bool is_platform_user(std::string_view text) {
	return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return is_alnum(c) || c == '_' || c == '-'; });
}

//TS 版 isSafeGitBranchName
bool is_safe_branch(const Json& value) {
	const auto& name = value.get_ref<const std::string&>();
	if (name.empty() || !is_alnum(name.front()) || name.find("..") != std::string::npos || name.find("//") != std::string::npos) return false;
	if (!std::all_of(name.begin(), name.end(), [](char c) { return is_alnum(c) || c == '.' || c == '_' || c == '/' || c == '-'; })) return false;
	std::size_t start = 0;
	while (start <= name.size()) {
		const auto end = std::min(name.find('/', start), name.size());
		const auto segment = std::string_view(name).substr(start, end - start);
		if (segment.empty() || segment.front() == '.' || segment.back() == '.' || segment.ends_with(".lock")) return false;
		start = end + 1;
	}
	return true;
}

std::size_t code_points(std::string_view text) {
	return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

//JS の length (UTF-16 の単位)
std::size_t js_length(std::string_view text) {
	return code_points(text) + static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) >= 0xF0; }));
}

bool is_unique(const Json& values) {
	std::set<std::string> seen;
	return std::all_of(values.begin(), values.end(), [&](const Json& v) { return seen.insert(v.get<std::string>()).second; });
}

//normalizeExtraChannelNames: 20 個まで、重なり・決まった名前・長すぎる名前があれば全体を断る
std::optional<Json> extra_channels(const Json& value) {
	static const std::set<std::string> kReserved = {"目標", "タスクボード", "チーム相談", "企画相談", "プログラマー", "デザイナー", "サウンド", "プランナー", "AI通知",
		"management", "AI依頼", "AI作業", "管理", "チーム相談フォーラム"};
	if (!value.is_array() || value.size() > 20) return std::nullopt;
	Json names = Json::array();
	for (const auto& item : value) {
		if (!item.is_string()) return std::nullopt;
		const Json name = lapilli::text::js_trim(item.get<std::string>());
		const auto& text = name.get_ref<const std::string&>();
		if (text.empty() || js_length(text) > 100 || kReserved.contains(text) || std::find(names.begin(), names.end(), name) != names.end()) return std::nullopt;
		names.push_back(name);
	}
	return names;
}

// ---- 部署の本文 ----

const zod::Type& department_settings_schema() {
	const auto project = [] { return zod::string().trim().regex(is_project_name, "invalid project name"); };
	const auto text = [](std::size_t max) { return zod::string().trim().min(1).max(max).optional(); };
	const auto mode = [] { return zod::enumeration({"inherit", "on", "off"}).default_value("inherit"); };
	const auto lowered = [](const Json& name) { return lapilli::text::ascii_lower(name.get<std::string>()); };
	static const zod::Type kSchema = zod::object({
		{"launch", zod::object({{"template", text(200)}, {"provider", text(50)}, {"model", text(200)}, {"reasoning_effort", text(50)}, {"project", project().optional()}})
			.strict().default_value(Json::object())},
		{"projects", zod::array(project(), std::nullopt, 200).default_value(Json::array())},
		{"output", zod::object({{"thinking", mode()}, {"status_card", mode()}, {"session_info_card", mode()}, {"cost_report", mode()}, {"intermediate", mode()},
			{"inject_transcript", mode()}, {"context_usage", mode()}, {"session_end_report", mode()}, {"working_post", mode()}}).strict().default_value(Json::object())},
		{"private", zod::object({{"enabled", zod::boolean().default_value(false)}, {"approver_min_role", zod::enumeration({"manager", "executive"}).default_value("manager")}})
			.strict().default_value(Json::object())},
		{"startup_inject", zod::enumeration({"full", "initial-only"}).default_value("full")},
		{"auto_check", zod::enumeration({"on", "off"}).default_value("on")},
		{"budget", zod::unknown().optional()},
		{"consult_tools", zod::enumeration({"restricted", "all"}).default_value("restricted")},
		{"audience", zod::enumeration({"standard", "non-engineer"}).default_value("standard")},
		{"consult_roles", zod::array(zod::object({{"role", zod::string().trim().min(1).max(100)},
			{"folder", zod::enumeration({"engineer", "planner", "designer", "sound", "general"})}}).strict(), std::nullopt, 100).default_value(Json::array())},
	}).strict()
		.refine([lowered](const Json& s) {
			std::set<std::string> seen;
			const auto& projects = s.at("projects");
			return std::all_of(projects.begin(), projects.end(), [&](const Json& p) { return seen.insert(lowered(p)).second; });
		}, "duplicate project", {"projects"})
		.refine([](const Json& s) { return !s.at("launch").contains("template") || !s.at("launch").contains("provider"); },
			"launch.template and launch.provider are mutually exclusive", {"launch"})
		.refine([lowered](const Json& s) {
			const auto& projects = s.at("projects");
			if (!s.at("launch").contains("project") || projects.empty()) return true;
			const auto wanted = lowered(s.at("launch").at("project"));
			return std::any_of(projects.begin(), projects.end(), [&](const Json& p) { return lowered(p) == wanted; });
		}, "launch.project must be one of projects", {"launch", "project"})
		.transform([](const Json& s) {
			auto out = s;
			out.erase("budget");
			return out;
		});
	return kSchema;
}

zod::StringType slug_type() { return zod::string().min(1).max(100).regex(is_slug); }
zod::Type id_type() { return zod::string().trim().min(1).max(120).nullable().optional(); }

const zod::Type& department_create_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(100)}, {"slug", slug_type()}, {"subsidiary_id", id_type()},
		{"description", zod::string().max(2000).default_value("")}, {"settings", department_settings_schema().default_value(Json::object())},
		{"rules_text", zod::string().max(50000).default_value("")}, {"sort_order", zod::number().integer().min(-1000000).max(1000000).default_value(0)},
		{"use_case_id", id_type()}, {"is_default", zod::boolean().optional()}}).strict();
	return kSchema;
}

const zod::Type& department_patch_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(100).optional()}, {"slug", slug_type().optional()},
		{"description", zod::string().max(2000).optional()}, {"settings", department_settings_schema().optional()}, {"rules_text", zod::string().max(50000).optional()},
		{"sort_order", zod::number().integer().min(-1000000).max(1000000).optional()}, {"use_case_id", id_type()}, {"is_default", zod::boolean().optional()}}).strict();
	return kSchema;
}

// ---- チームの本文 ----

const zod::Type& team_settings_schema() {
	const auto role = [] { return zod::string().trim().min(1).max(100).refine(is_team_role_name, "Invalid input"); };
	static const zod::Type kSchema = zod::object({
		{"retire_empty_legacy_channels", zod::boolean().optional()},
		{"discord_role_names", zod::array(role(), std::nullopt, 20).refine(is_unique, "Invalid input").optional()},
		{"discord_member_tags", zod::record(zod::array(zod::string().refine([](const Json& tag) {
			const auto length = code_points(tag.get_ref<const std::string&>());
			return length >= 1 && length <= 32;
		}, "expected a tag of 1–32 characters"), std::nullopt, 10)).optional()},
		{"extra_channels", zod::unknown().refine([](const Json& v) { return extra_channels(v).has_value(); },
			"expected up to 20 distinct non-reserved channel names of 1–100 characters").transform([](const Json& v) { return *extra_channels(v); }).optional()},
		{"revisor_lane", zod::enumeration({"local", "github"}).optional()},
		{"pr_rules", zod::object({{"base", zod::string().trim().min(1).max(200).refine(is_safe_branch, "invalid git branch name")}, {"push", zod::literal("revisor")}})
			.strict().optional()},
		{"test_policy", zod::enumeration({"confirm-queue", "custos-unity"}).optional()},
		{"worktree", zod::enumeration({"allowed", "repo-root-only"}).optional()},
		{"visibility", zod::enumeration({"public", "private"}).optional()},
		{"vibes_defaults", zod::object({{"claim_sec", zod::number().integer().positive().max(86400)}}).strict().optional()},
	}).strict().refine([](const Json& s) {
		if (!s.contains("discord_member_tags")) return true;
		const Json roles = s.value("discord_role_names", Json::array());
		return std::ranges::all_of(s.at("discord_member_tags").items(), [&](const auto& tag) { return std::find(roles.begin(), roles.end(), Json(tag.key())) != roles.end(); });
	}, "each tag key must be a registered Discord role name", {"discord_member_tags"});
	return kSchema;
}

zod::Type repositories_type() {
	return zod::array(zod::string().trim().min(1).max(500), std::nullopt, 200).refine(is_unique, "duplicate repository").default_value(Json::array());
}

const zod::Type& team_create_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(100)}, {"slug", slug_type()}, {"subsidiary_id", id_type()},
		{"department_id", id_type()}, {"repos", repositories_type()}, {"settings", team_settings_schema().default_value(Json::object())},
		{"rules_text", zod::string().max(50000).default_value("")}});
	return kSchema;
}

//所有する会社は変えられない (知らない鍵として落とす)
const zod::Type& team_patch_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().trim().min(1).max(100).optional()}, {"slug", slug_type().optional()}, {"department_id", id_type()},
		{"repos", repositories_type().optional()}, {"settings", team_settings_schema().default_value(Json::object()).optional()},
		{"rules_text", zod::string().max(50000).default_value("").optional()}});
	return kSchema;
}

// ---- 依頼者メモと子会社の本文 ----

const zod::Type& profile_schema() {
	static const zod::Type kSchema = zod::object({{"subsidiary_id", zod::string().trim().min(1).max(120).nullable().default_value(nullptr)},
		{"platform", zod::enumeration({"discord", "slack"})}, {"platform_user_id", zod::string().trim().min(1).max(64).regex(is_platform_user)},
		{"display_name", zod::string().max(100).optional()}, {"skill_level", zod::string().max(200).optional()}, {"role_title", zod::string().max(200).optional()},
		{"activities", zod::string().max(4000).optional()}, {"notes", zod::string().max(8000).optional()}}).strict();
	return kSchema;
}

zod::ObjectType::Shape subsidiary_shape() {
	const auto nullable = [](std::size_t max) { return zod::string().max(max).nullable().optional(); };
	return {{"display_name", zod::string().max(120).optional()}, {"description", zod::string().max(2000).optional()},
		{"platform", zod::enumeration({"discord", "slack"}).optional()}, {"mode", zod::enumeration({"subsidiary", "desk"}).optional()}, {"enabled", zod::boolean().optional()},
		{"guild_id", nullable(64)}, {"application_id", nullable(64)}, {"channel_id", nullable(64)}, {"bot_token", nullable(200)}, {"app_token", nullable(200)},
		{"guard_model", zod::string().max(64).optional()}, {"guard_scope", zod::string().max(8000).optional()}, {"default_team_id", id_type()},
		{"projects", zod::array(zod::string().trim().min(1).max(120), std::nullopt, 200).optional()}};
}

const zod::Type& subsidiary_create_schema() {
	static const zod::Type kSchema = zod::object({{"name", zod::string().min(1).max(120)}}).extend(subsidiary_shape());
	return kSchema;
}

const zod::Type& subsidiary_patch_schema() {
	static const zod::Type kSchema = zod::object(subsidiary_shape());
	return kSchema;
}

const zod::Type& deploy_notify_schema() {
	static const zod::Type kSchema = zod::array(zod::object({{"kind", zod::enumeration({"discord", "slack", "subsidiary-channel"})},
		{"target", zod::string().trim().max(200)}, {"enabled", zod::boolean().default_value(true)}}).strict(), std::nullopt, 50);
	return kSchema;
}

const zod::Type& deploy_projects_schema() {
	static const zod::Type kSchema = zod::object({{"projects", zod::array(zod::string().trim().min(1).max(120), std::nullopt, 200)}}).strict();
	return kSchema;
}

const zod::Type& lock_schema() {
	static const zod::Type kSchema = zod::object({{"platform", zod::enumeration({"discord", "slack"})}, {"platform_user_id", zod::string().max(64)},
		{"user_label", zod::string().max(120).optional()}, {"reason", zod::string().max(2000).optional()}});
	return kSchema;
}

// ---- 応答 ----

ServerResponse detailed(const char* error, const zod::Outcome& outcome) { return json_response(400, Json{{"error", error}, {"detail", outcome.flatten()}}); }

std::optional<std::string> query_value(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}

//?subsidiary_id= (前後の空白を除き、空なら本社)
std::optional<std::string> organization_of(const ServerRequest& request) {
	auto id = lapilli::text::js_trim(query_value(request, "subsidiary_id").value_or(""));
	return id.empty() ? std::nullopt : std::optional(std::move(id));
}

//部署ごとの方針 (inherit は全体に従う) を「出すか」に解決する。子会社の総務の既定は一部を出さない
Json effective_output(const Json& output, const Json& row, bool thinking) {
	static constexpr std::array<std::string_view, 4> kQuiet = {"thinking", "intermediate", "inject_transcript", "context_usage"};
	const auto slug = row.at("slug").get<std::string>();
	const bool general = !row.at("subsidiary_id").is_null() && !row.at("subsidiary_id").get<std::string>().empty() && (slug == "general" || slug == "general-affairs");
	Json out = Json::object();
	for (const auto& [item, value] : output.items()) {
		const auto mode = value.get<std::string>();
		const bool quiet = general && std::find(kQuiet.begin(), kQuiet.end(), item) != kQuiet.end();
		out[item] = mode == "on" || (mode == "inherit" && !quiet && (item != "thinking" || thinking));
	}
	return out;
}

Json department_json(const Json& row, bool thinking) {
	Json settings = nullptr;
	Json settings_error = nullptr;
	try {
		const auto parsed = department_settings_schema().parse(lapilli::json::parse(row.at("settings_json").get<std::string>()));
		//一覧を落とさず、壊れた行だと分かる形で返す
		if (parsed.ok()) settings = *parsed.value;
		else settings_error = parsed.message();
	} catch (const std::exception& error) {
		settings_error = error.what();
	}
	auto out = row;
	out["effective_output"] = settings.is_null() ? Json(nullptr) : effective_output(settings.at("output"), row, thinking);
	out["settings"] = std::move(settings);
	out["settings_error"] = std::move(settings_error);
	out["archived"] = !row.at("archived_at").is_null();
	out["is_default"] = row.at("is_default") == 1;
	return out;
}

ServerResponse department_answer(const org::Result<Json>& result, int ok_status) {
	if (result.value) return json_response(ok_status, Json{{"department", department_json(*result.value, false)}});
	const auto& code = result.refusal.code;
	const int status = code == "subsidiary_not_found" || code == "department_not_found" ? 404 : code == "department_slug_taken" || code == "department_archived" ? 409 : 400;
	Json body{{"error", code}};
	for (const auto& [name, value] : result.refusal.more.items()) body[name] = value;
	return json_response(status, body);
}

//部署の既定の起動が、在る provider とテンプレートを指すか
std::optional<ServerResponse> launch_refusal(org::Store& store, const Json& settings) {
	static constexpr std::array<std::string_view, 7> kProviders = {"claude", "codex", "codex-sdk", "gemini", "agy", "grok", "gemma4-12"};
	const auto& launch = settings.at("launch");
	const auto provider = org::text_of(launch, "provider");
	const auto refuse = [](const std::string& detail) { return json_response(400, Json{{"error", "invalid_department"}, {"detail", detail}}); };
	if (provider && std::find(kProviders.begin(), kProviders.end(), *provider) == kProviders.end()) return refuse("unknown provider: " + *provider);
	const auto call_name = org::text_of(launch, "template");
	if (call_name && !org::is_active_template(store, *call_name)) return refuse("unknown or inactive template: " + *call_name);
	return std::nullopt;
}

std::optional<ServerResponse> departments(const OrgRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	const bool thinking = deps.thinking_messages && deps.thinking_messages();
	const auto& method = request.method;
	if (parts.empty() && is_read(request)) {
		Json rows = Json::array();
		for (const auto& row : org::list_departments(store, {query_value(request, "all_organizations") == "1", organization_of(request), query_value(request, "include_archived") == "1"})) {
			rows.push_back(department_json(row, thinking));
		}
		return json_response(200, Json{{"departments", std::move(rows)}});
	}
	if (parts.size() == 1 && is_read(request)) {
		const auto row = org::find_department(store, parts[0]);
		return row ? json_response(200, Json{{"department", department_json(*row, thinking)}}) : error_response(404, "department_not_found");
	}
	if (parts.size() == 2 && method == "POST" && (parts[1] == "archive" || parts[1] == "restore")) {
		return department_answer(org::set_department_archived(store, deps.clock, parts[0], parts[1] == "archive"), 200);
	}
	const bool create = parts.empty() && method == "POST";
	if (!create && !(parts.size() == 1 && method == "PATCH")) return std::nullopt;
	const auto parsed = (create ? department_create_schema() : department_patch_schema()).parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return detailed("invalid_department", parsed);
	if (parsed.value->contains("settings")) {
		if (auto refused = launch_refusal(store, parsed.value->at("settings"))) return refused;
	}
	return create ? department_answer(org::create_department(store, deps.clock, *parsed.value), 201)
				  : department_answer(org::update_department(store, deps.clock, parts[0], *parsed.value), 200);
}

struct BrokenTeamSettings : std::runtime_error {
	using std::runtime_error::runtime_error;
};

Json team_json(org::Store& store, const Json& row) {
	//読めない設定を空に置き換えない (範囲の決まりが黙って消える)
	const auto settings = Json::parse(row.at("settings_json").get<std::string>(), nullptr, false);
	const auto parsed = team_settings_schema().parse(settings.is_discarded() ? Json(nullptr) : settings);
	if (!parsed.ok()) throw BrokenTeamSettings("team settings are broken: " + row.at("id").get<std::string>());
	auto out = row;
	out["settings"] = *parsed.value;
	out["repos"] = org::team_repos(store, row.at("id").get<std::string>());
	out["suspended"] = !row.at("suspended_at").is_null();
	return out;
}

ServerResponse team_answer(org::Store& store, const org::Result<Json>& result, int ok_status) {
	if (result.value) return json_response(ok_status, Json{{"team", team_json(store, *result.value)}});
	const auto& code = result.refusal.code;
	return error_response(code == "subsidiary_not_found" || code == "not_found" ? 404 : code == "team_slug_taken" ? 409 : 400, code);
}

std::optional<ServerResponse> teams(const OrgRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	const auto& method = request.method;
	if (parts.empty() && is_read(request)) {
		Json rows = Json::array();
		for (const auto& row : org::list_teams(store, organization_of(request))) {
			try {
				rows.push_back(team_json(store, row));
			} catch (const BrokenTeamSettings& error) {
				//1 つのチームの壊れた設定で、一覧を全部は止めない。空の設定に見せず、読めないと示す
				auto broken = row;
				broken["settings"] = nullptr;
				broken["settings_error"] = error.what();
				broken["repos"] = org::team_repos(store, row.at("id").get<std::string>());
				broken["suspended"] = !row.at("suspended_at").is_null();
				rows.push_back(std::move(broken));
			}
		}
		return json_response(200, Json{{"teams", std::move(rows)}});
	}
	//コストの系列は Cc が起こしたセッションの記録から作る物で、C++ 版には無い
	if (parts.size() == 2 && parts[1] == "cost" && is_read(request)) return error_response(503, "metrics_unavailable");
	if (parts.size() == 2 && method == "POST" && (parts[1] == "suspend" || parts[1] == "resume")) {
		const bool suspend = parts[1] == "suspend";
		const auto before = org::find_team(store, parts[0], true);
		const auto row = org::set_team_suspended(store, deps.clock, parts[0], suspend);
		if (deps.team_discord && before && row && before->at("suspended_at").is_null() == suspend) {
			deps.team_discord->team_changed(row->at("id").get<std::string>(), {"suspended_at"});
		}
		return row ? json_response(200, Json{{"team", team_json(store, *row)}}) : error_response(404, "not_found");
	}
	const bool create = parts.empty() && method == "POST";
	if (!create && !(parts.size() == 1 && method == "PATCH")) return std::nullopt;
	const auto parsed = (create ? team_create_schema() : team_patch_schema()).parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return detailed("invalid_team", parsed);
	const auto saved = create ? org::create_team(store, deps.clock, *parsed.value) : org::update_team(store, deps.clock, parts[0], *parsed.value);
	if (deps.team_discord && saved.value) {
		std::vector<std::string> fields;
		for (const auto& [name, value] : parsed.value->items()) fields.push_back(name);
		if (create) deps.team_discord->team_created(*saved.value);
		else deps.team_discord->team_changed(parts[0], fields);
	}
	return team_answer(store, saved, create ? 201 : 200);
}

std::optional<ServerResponse> requester_profiles(const OrgRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	if (parts.empty() && is_read(request)) return json_response(200, Json{{"profiles", org::list_requester_profiles(store, organization_of(request))}});
	if (parts.empty() && request.method == "PUT") {
		const auto parsed = profile_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return detailed("invalid_profile", parsed);
		return json_response(200, Json{{"profile", org::put_requester_profile(store, deps.clock, *parsed.value)}});
	}
	if (parts.size() == 1 && request.method == "DELETE") {
		return org::delete_requester_profile(store, parts[0]) ? json_response(200, Json{{"ok", true}}) : error_response(404, "profile_not_found");
	}
	return std::nullopt;
}

// ---- 子会社 ----

Json delegation_json(const Json& row) {
	Json schema = Json::array();
	try {
		schema = lapilli::json::parse(row.at("input_schema").get<std::string>());
	} catch (const std::exception&) {
		//壊れた行は空の入力として見せる (TS 版と同じ)
	}
	Json out = Json::object();
	for (const char* key : {"call_name", "is_default", "title", "description", "target_provider", "model", "prompt_template", "input_schema", "default_cwd", "project", "emoji",
			 "created_at", "updated_at"}) {
		out[key] = row.at(key);
	}
	out["is_default"] = row.at("is_default") == 1;
	out["input_schema"] = std::move(schema);
	return out;
}

Json delegations_json(org::Store& store, const std::string& id) {
	Json out = Json::array();
	for (const auto& row : org::subsidiary_delegations(store, id)) out.push_back(delegation_json(row));
	return out;
}

Json notify_json(org::Store& store, const std::string& id) {
	Json out = Json::array();
	for (auto row : org::subsidiary_deploy_notify(store, id)) {
		row["enabled"] = row.at("enabled") == 1;
		out.push_back(std::move(row));
	}
	return out;
}

//トークンは値を返さず、入っているかだけ
Json subsidiary_json(org::Store& store, const Json& row) {
	const auto id = row.at("id").get<std::string>();
	const auto is_set = [&](const char* name) { return !org::text_of(row, name).value_or("").empty(); };
	auto out = row;
	out.erase("bot_token_enc");
	out.erase("app_token_enc");
	out["projects"] = org::subsidiary_projects(store, id);
	out["deploy_notify_projects"] = org::subsidiary_deploy_projects(store, id);
	out["deploy_notify"] = notify_json(store, id);
	out["enabled"] = row.at("enabled") == 1;
	out["bot_token_set"] = is_set("bot_token_enc");
	out["app_token_set"] = is_set("app_token_enc");
	out["running"] = false;	//子会社の Bot は依頼からセッションを起こすための物で、C++ 版は動かさない
	return out;
}

//本文のトークンを暗号化した列に置き換える。箱が無ければ断る
std::optional<ServerResponse> seal_tokens(const OrgRouteDeps& deps, Json& body) {
	for (const auto& [name, column] : {std::pair{"bot_token", "bot_token_enc"}, std::pair{"app_token", "app_token_enc"}}) {
		if (!body.contains(name)) continue;
		const auto value = lapilli::text::js_trim(org::text_of(body, name).value_or(""));
		body.erase(name);
		if (value.empty()) {
			body[column] = nullptr;
			continue;
		}
		if (!deps.secret_box) return error_response(503, "secret_key_unavailable");
		body[column] = deps.secret_box->encrypt(value);
	}
	return std::nullopt;
}

ServerResponse create_subsidiary(const OrgRouteDeps& deps, const ServerRequest& request) {
	auto& store = *deps.store;
	const auto parsed = subsidiary_create_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return detailed("invalid_body", parsed);
	auto body = *parsed.value;
	//作る前の子会社はチームを持てない
	if (!org::text_of(body, "default_team_id").value_or("").empty()) return error_response(400, "default_team_must_be_assigned_after_create");
	const auto wanted = body.at("name").get<std::string>();
	if (org::is_subsidiary_name(wanted) && org::subsidiary_name_taken(store, wanted)) return error_response(409, "name_taken");
	if (auto refused = seal_tokens(deps, body)) return std::move(*refused);
	const auto name = org::resolve_subsidiary_name(store, deps.clock, wanted, org::text_of(body, "display_name").value_or(""));
	const auto row = org::create_subsidiary(store, deps.clock, name, body);
	if (body.contains("projects")) org::set_subsidiary_projects(store, row.at("id").get<std::string>(), body.at("projects").get<std::vector<std::string>>());
	return json_response(201, Json{{"subsidiary", subsidiary_json(store, row)}, {"name_normalized", name.normalized}, {"name_source", name.source}});
}

ServerResponse update_subsidiary(const OrgRouteDeps& deps, const ServerRequest& request, const std::string& id) {
	auto& store = *deps.store;
	const auto parsed = subsidiary_patch_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return detailed("invalid_body", parsed);
	auto body = *parsed.value;
	if (const auto team_id = org::text_of(body, "default_team_id"); team_id && !team_id->empty()) {
		const auto team = org::find_team(store, *team_id, false);
		if (!team || org::text_of(*team, "subsidiary_id") != id) return error_response(400, "default_team_not_owned_by_subsidiary");
	}
	if (auto refused = seal_tokens(deps, body)) return std::move(*refused);
	if (body.contains("projects")) org::set_subsidiary_projects(store, id, body.at("projects").get<std::vector<std::string>>());
	const auto row = org::update_subsidiary(store, deps.clock, id, body);
	return json_response(200, Json{{"subsidiary", row ? subsidiary_json(store, *row) : Json(nullptr)}});
}

Json locks_json(org::Store& store, const std::string& id) { return Json(org::subsidiary_locks(store, id)); }

//数の query (1〜max。無い・数でなければ fallback)
std::int64_t clamped_query(const ServerRequest& request, std::string_view name, std::int64_t fallback, std::int64_t max) {
	const auto raw = query_value(request, name);
	if (!raw) return fallback;
	const auto value = shared::parse_number(*raw);
	return value ? static_cast<std::int64_t>(std::clamp(*value, 1.0, static_cast<double>(max))) : fallback;
}

ServerResponse subsidiary_detail(org::Store& store, const Json& row) {
	const auto id = row.at("id").get<std::string>();
	Json team_rows = Json::array();
	for (const auto& team : org::list_teams(store, id)) {
		auto out = team;
		Json settings = Json::object();
		try {
			settings = lapilli::json::parse(team.at("settings_json").get<std::string>());
		} catch (const std::exception&) {
			//壊れた設定は空として見せる (TS 版と同じ)
		}
		out["settings"] = std::move(settings);
		out["repos"] = org::team_repos(store, team.at("id").get<std::string>());
		out["suspended"] = !team.at("suspended_at").is_null();
		team_rows.push_back(std::move(out));
	}
	return json_response(200, Json{{"subsidiary", subsidiary_json(store, row)}, {"delegations", delegations_json(store, id)}, {"locks", locks_json(store, id)},
		{"requests", org::subsidiary_requests(store, id, 50)}, {"teams", std::move(team_rows)}});
}

ServerResponse subsidiary_list(const OrgRouteDeps& deps) {
	auto& store = *deps.store;
	Json rows = Json::array();
	for (const auto& row : org::list_subsidiaries(store)) {
		const auto id = row.at("id").get<std::string>();
		auto out = subsidiary_json(store, row);
		out["delegations"] = delegations_json(store, id);
		out["lock_count"] = org::subsidiary_locks(store, id).size();
		out["requests_24h"] = org::subsidiary_requests_since(store, id, deps.clock.now_ms() - kDayMs);
		rows.push_back(std::move(out));
	}
	return json_response(200, Json{{"subsidiaries", std::move(rows)}});
}

// ---- 子会社の Discord (本社の Bot で読むだけ) ----

ServerResponse discord_channels(const notify::DiscordRest& rest, const std::string& guild_id) {
	const auto listed = rest.call("GET", "/guilds/" + guild_id + "/channels", std::nullopt);
	if (!listed.ok || !listed.body || !listed.body->is_array()) return error_response(502, "discord_api_error");
	Json channels = Json::array();
	for (const auto& channel : *listed.body) {
		channels.push_back(Json{{"id", channel.value("id", Json(""))}, {"name", channel.value("name", Json(""))}, {"type", channel.value("type", Json(0))},
			{"parent_id", channel.value("parent_id", Json(nullptr))}});
	}
	return json_response(200, Json{{"channels", std::move(channels)}});
}

Json discord_message(const Json& message) {
	const Json author = message.contains("author") && message.at("author").is_object() ? message.at("author") : Json::object();
	const auto shown = org::text_of(author, "global_name").value_or("");
	const Json attachments = message.value("attachments", Json::array());
	return Json{{"id", message.value("id", Json(""))}, {"author_id", org::text_of(author, "id").value_or("")},
		{"author_name", shown.empty() ? org::text_of(author, "username").value_or("") : shown}, {"bot", author.value("bot", Json(false)) == true},
		{"ts", message.value("timestamp", Json(""))}, {"content", org::text_of(message, "content").value_or("")},
		{"attachment_count", attachments.is_array() ? attachments.size() : 0}};
}

ServerResponse discord_messages(const notify::DiscordRest& rest, const ServerRequest& request, const std::string& guild_id, const std::string& channel_id) {
	const auto before = lapilli::text::js_trim(query_value(request, "before").value_or(""));
	if (!notify::is_snowflake(channel_id) || (!before.empty() && !notify::is_snowflake(before))) return error_response(400, "invalid_discord_id");
	//チャンネルがその子会社のサーバーの物かを必ず確かめる (ID の直指定で本社など別のサーバーを読ませない)
	const auto channel = rest.call("GET", "/channels/" + channel_id, std::nullopt);
	if (!channel.ok || !channel.body || !channel.body->is_object()) return error_response(502, "discord_api_error");
	if (org::text_of(*channel.body, "guild_id") != guild_id) return error_response(403, "channel_not_in_subsidiary_guild");
	const auto limit = clamped_query(request, "limit", 50, 100);
	const auto read = rest.call("GET", "/channels/" + channel_id + "/messages?limit=" + std::to_string(limit) + (before.empty() ? "" : "&before=" + before), std::nullopt);
	if (!read.ok || !read.body || !read.body->is_array()) return error_response(502, "discord_api_error");
	//Discord は新しい順で返す。読み物としては古い順が扱いやすい
	Json messages = Json::array();
	for (auto it = read.body->rbegin(); it != read.body->rend(); ++it) messages.push_back(discord_message(*it));
	return json_response(200, Json{{"messages", std::move(messages)}});
}

ServerResponse subsidiary_discord(const OrgRouteDeps& deps, const ServerRequest& request, const Json& row, const std::optional<std::string>& channel_id) {
	if (!deps.headquarters_rest) return error_response(503, "discord_read_unavailable");
	const auto guild_id = org::text_of(row, "guild_id").value_or("");
	if (guild_id.empty()) return error_response(400, "guild_id_not_set");
	if (!notify::is_snowflake(guild_id)) return error_response(400, channel_id ? "invalid_discord_id" : "invalid_guild_id");
	return channel_id ? discord_messages(*deps.headquarters_rest, request, guild_id, *channel_id) : discord_channels(*deps.headquarters_rest, guild_id);
}

//GET /:id/discord/channels か GET /:id/discord/channels/:channelId/messages
bool is_discord_read(const std::vector<std::string>& parts) {
	return parts.size() >= 3 && parts[1] == "discord" && parts[2] == "channels" && (parts.size() == 3 || (parts.size() == 5 && parts[4] == "messages"));
}

std::optional<ServerResponse> subsidiaries(const OrgRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	const auto& method = request.method;
	if (parts.empty()) {
		if (is_read(request)) return subsidiary_list(deps);
		return method == "POST" ? std::optional(create_subsidiary(deps, request)) : std::nullopt;
	}
	const auto& id = parts[0];
	if (is_discord_read(parts) && is_read(request)) {
		const auto row = org::find_subsidiary(store, id);
		return row ? subsidiary_discord(deps, request, *row, parts.size() == 5 ? std::optional(parts[3]) : std::nullopt) : error_response(404, "not_found");
	}
	const auto action = parts.size() > 1 ? parts[1] : std::string();
	const bool known = (parts.size() == 1 && (is_read(request) || method == "PATCH" || method == "DELETE")) ||
		(parts.size() == 2 && ((method == "PUT" && (action == "deploy-notify" || action == "deploy-notify-projects")) || (action == "requests" && is_read(request)) ||
								  (action == "locks" && (is_read(request) || method == "POST")) ||
								  (method == "POST" && (action == "start" || action == "stop" || action == "restart")))) ||
		(parts.size() == 4 && action == "locks" && method == "DELETE");
	if (!known) return std::nullopt;
	if (parts.size() == 4) return json_response(200, Json{{"ok", org::unlock_requester(store, id, parts[2], parts[3])}});
	const auto row = org::find_subsidiary(store, id);
	if (method == "POST" && action != "locks") {
		if (action == "stop") return json_response(200, Json{{"ok", true}, {"status", "already_stopped"}});
		return json_response(200, Json{{"ok", false}, {"status", "error"}, {"error", row ? "C++ 版の Cc は子会社の Bot を動かしません" : "subsidiary not found"}});
	}
	if (!row) return error_response(404, "not_found");
	if (parts.size() == 1) {
		if (is_read(request)) return subsidiary_detail(store, *row);
		if (method == "PATCH") return update_subsidiary(deps, request, id);
		if (!org::list_teams(store, id).empty()) return error_response(409, "subsidiary_has_teams");
		return org::delete_subsidiary(store, id) ? json_response(200, Json{{"ok", true}}) : error_response(404, "not_found");
	}
	if (action == "requests") return json_response(200, Json{{"requests", org::subsidiary_requests(store, id, clamped_query(request, "limit", 100, 500))}});
	if (action == "locks" && is_read(request)) return json_response(200, Json{{"locks", locks_json(store, id)}});
	const auto body = zod::read_body(request, kBodyLimit);
	if (action == "locks") {
		const auto parsed = lock_schema().parse(body);
		if (!parsed.ok()) return detailed("invalid_body", parsed);
		org::lock_requester(store, deps.clock, id, *parsed.value);
		return json_response(200, Json{{"ok", true}, {"locks", locks_json(store, id)}});
	}
	if (action == "deploy-notify") {
		const auto parsed = deploy_notify_schema().parse(body);
		if (!parsed.ok()) return detailed("invalid_deploy_notify", parsed);
		org::set_subsidiary_deploy_notify(store, id, *parsed.value);
		return json_response(200, Json{{"deploy_notify", notify_json(store, id)}});
	}
	const auto parsed = deploy_projects_schema().parse(body);
	if (!parsed.ok()) return detailed("invalid_deploy_notify_projects", parsed);
	org::set_subsidiary_deploy_projects(store, id, parsed.value->at("projects").get<std::vector<std::string>>());
	return json_response(200, Json{{"deploy_notify_projects", org::subsidiary_deploy_projects(store, id)}});
}

using Handler = std::optional<ServerResponse> (*)(const OrgRouteDeps&, const ServerRequest&, const std::vector<std::string>&);

} // namespace

std::optional<ServerResponse> handle_org(const OrgRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	static constexpr std::array<std::pair<std::string_view, Handler>, 4> kRoots = {{{"/v1/departments", departments}, {"/v1/teams", teams},
		{"/v1/requester-profiles", requester_profiles}, {"/v1/subsidiaries", subsidiaries}}};
	for (const auto& [root, handler] : kRoots) {
		const auto rest = path_below(request.path, root);
		if (!rest) continue;
		if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
		const auto parts = path_segments(*rest);
		const bool card = root == "/v1/teams" && is_team_card_post(request, parts);
		if (auto refused = card ? viewer_rejection(request, context) : admin_rejection(request, context)) return refused;
		if (!deps.store) return error_response(503, "org_registry_unavailable");
		if (card) return handle_team_card(*deps.store, deps.team_discord, request, parts[0]);
		if (root == "/v1/teams" && is_team_role_post(request, parts)) return handle_team_role(*deps.store, deps.team_discord, request, context, parts);
		if (!is_read(request) && !deps.write_enabled) return error_response(503, "org_write_disabled");
		try {
			return handler(deps, request, parts);	//写していない口は後ろの理由付き 404 へ
		} catch (const BrokenTeamSettings& error) {
			return json_response(500, Json{{"error", "team_settings_broken"}, {"detail", error.what()}});
		}
	}
	return std::nullopt;
}

bool org_routes_need_lane(const ServerRequest& request) {
	if (const auto rest = path_below(request.path, "/v1/teams")) return is_team_role_post(request, path_segments(*rest));
	const auto rest = path_below(request.path, "/v1/subsidiaries");
	return rest && is_discord_read(path_segments(*rest));
}

} // namespace concordia::http
