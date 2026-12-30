// Domain: project-code-registry
// @spec Project code registry / 操作面
#include "projects/views.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::projects {

using lapilli::Json;

namespace {

bool name_char(char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

bool all_name_chars(std::string_view text) {
	return !text.empty() && std::all_of(text.begin(), text.end(), name_char);
}

bool istarts_with(std::string_view text, std::string_view prefix) {
	return text.size() >= prefix.size() && lapilli::text::ascii_iequals(text.substr(0, prefix.size()), prefix);
}

bool iends_with(std::string_view text, std::string_view suffix) {
	return text.size() >= suffix.size() && lapilli::text::ascii_iequals(text.substr(text.size() - suffix.size()), suffix);
}

//TS 版 SUBSIDIARY_SCOPES
bool is_scope(const std::string& scope) {
	return scope == "none" || scope == "operating" || scope == "all" || scope == "selected";
}

Json preference(bool configured, bool enabled, bool hq, const std::string& scope, Json ids) {
	Json out = Json::object();
	out["configured"] = configured;
	out["enabled"] = enabled;
	out["hq"] = hq;
	out["subsidiary_scope"] = scope;
	out["subsidiary_ids"] = std::move(ids);
	return out;
}

Json disabled_preference() {
	return preference(true, false, false, "none", Json::array());
}

Json nullable(const std::optional<std::string>& value) {
	return value ? Json(*value) : Json(nullptr);
}

} // namespace

std::optional<std::string> owner_repo_from_origin(std::string_view origin) {
	const std::string trimmed = lapilli::text::js_trim(origin);
	std::string_view rest(trimmed);
	if (istarts_with(rest, "https://github.com/")) rest.remove_prefix(19);
	else if (istarts_with(rest, "http://github.com/")) rest.remove_prefix(18);
	else if (istarts_with(rest, "git@github.com:")) rest.remove_prefix(15);
	else return std::nullopt;
	//([A-Za-z0-9_.-]+)\/([A-Za-z0-9_.-]+?)(?:\.git)?\/?$ (大小を無視)
	const auto slash = rest.find('/');
	if (slash == std::string_view::npos) return std::nullopt;
	const std::string_view owner = rest.substr(0, slash);
	std::string_view name = rest.substr(slash + 1);
	if (!name.empty() && name.back() == '/') name.remove_suffix(1);
	//名前は最短で採るので、.git で終わり、それを除いても 1 文字以上残るなら .git を外す
	if (iends_with(name, ".git") && name.size() > 4) name.remove_suffix(4);
	if (!all_name_chars(owner) || !all_name_chars(name)) return std::nullopt;
	return std::string(owner) + "/" + std::string(name);
}

bool is_project_code_syntax(std::string_view code) {
	if (code.empty() || code.size() > 32) return false;
	const char first = code.front();
	if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z'))) return false;
	return std::all_of(code.begin() + 1, code.end(), [](char c) {
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
	});
}

Json deploy_notify_json(const std::string& raw) {
	Json out = Json::array();
	const auto parsed = lapilli::json::try_parse(raw);
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (!item.is_object()) continue;
		const auto target = item.find("target");
		const auto kind = item.find("kind");
		if (target == item.end() || !target->is_string() || kind == item.end() || !kind->is_string()) continue;
		const auto k = kind->get<std::string>();
		if (k == "discord" || k == "slack" || k == "cc-channel") out.push_back(item);
	}
	return out;
}

Json notification_preference_json(const std::optional<std::string>& raw) {
	if (!raw) return preference(false, true, true, "operating", Json::array());
	const auto value = lapilli::json::try_parse(*raw);
	if (!value || !value->is_object()) return disabled_preference();
	const auto enabled = value->find("enabled");
	const auto hq = value->find("hq");
	const auto scope = value->find("subsidiary_scope");
	const auto ids = value->find("subsidiary_ids");
	if (enabled == value->end() || !enabled->is_boolean() || hq == value->end() || !hq->is_boolean()) return disabled_preference();
	if (scope == value->end() || !scope->is_string() || !is_scope(scope->get<std::string>())) return disabled_preference();
	if (ids == value->end() || !ids->is_array()) return disabled_preference();
	if (!std::all_of(ids->begin(), ids->end(), [](const Json& id) { return id.is_string(); })) return disabled_preference();
	const std::string scope_name = scope->get<std::string>();
	return preference(true, enabled->get<bool>(), hq->get<bool>(), scope_name, selected_subsidiaries(*value));
}

std::vector<std::string> selected_subsidiaries(const Json& input) {
	//selected のときだけ、前後の空白を落とした空でない ID を最初の順で重ねずに残す。ほかの範囲では常に空
	std::vector<std::string> out;
	if (input.at("subsidiary_scope").get<std::string>() != "selected") return out;
	for (const auto& id : input.at("subsidiary_ids")) {
		auto trimmed = lapilli::text::js_trim(id.get<std::string>());
		if (trimmed.empty() || std::find(out.begin(), out.end(), trimmed) != out.end()) continue;
		out.push_back(std::move(trimmed));
	}
	return out;
}

std::string serialize_notification_preference(const Json& input) {
	return lapilli::json::stringify(Json{{"enabled", input.at("enabled")}, {"hq", input.at("hq")}, {"subsidiary_scope", input.at("subsidiary_scope")},
		{"subsidiary_ids", selected_subsidiaries(input)}});
}

Json case_collision_warnings(const std::string& code, const std::vector<ProjectCodeRow>& registered) {
	std::vector<std::string> conflicts;
	for (const auto& row : registered) {
		if (row.code != code && lapilli::text::ascii_iequals(row.code, code)) conflicts.push_back(row.code);
	}
	if (conflicts.empty()) return Json::array();
	std::sort(conflicts.begin(), conflicts.end());
	return Json::array({Json{{"kind", "case_collision"}, {"code", code}, {"conflicts_with", conflicts}}});
}

Json response_row_json(const ProjectCodeRow& row) {
	Json out = Json::object();
	out["code"] = row.code;
	out["project"] = row.project;
	out["repo_path"] = row.repo_path;
	out["domain_review"] = row.domain_review;
	out["ddd_enabled"] = row.ddd_enabled;
	out["contract_enabled"] = row.contract_enabled;
	out["tests_required"] = row.tests_required;
	out["ontime_tests_required"] = row.ontime_tests_required;
	out["conflux_flow"] = row.conflux_flow;
	out["deploy_notify"] = deploy_notify_json(row.deploy_notify);
	out["revisor_workflow"] = nullable(row.revisor_workflow);
	return out;
}

Json list_json(const std::vector<ProjectCodeRow>& rows) {
	Json out = Json::object();
	out["source"] = "concordia-db";
	Json codes = Json::array();
	Json entries = Json::array();
	for (const auto& row : rows) {
		codes.push_back(response_row_json(row));
		entries.push_back(Json::array({row.code, row.project}));
	}
	out["project_codes"] = std::move(codes);
	Json categories = Json::array();
	if (!rows.empty()) {
		Json category = Json::object();
		category["name"] = "Concordia registry";
		category["entries"] = std::move(entries);
		categories.push_back(std::move(category));
	}
	out["categories"] = std::move(categories);
	return out;
}

Json admin_row_json(const ProjectCodeRow& row) {
	Json e = Json::object();
	e["code"] = row.code;
	e["project"] = row.project;
	e["repo_path"] = row.repo_path;
	e["repo_origin"] = nullable(row.repo_origin);
	e["domain_review"] = row.domain_review;
	e["ddd_enabled"] = row.ddd_enabled;
	e["contract_enabled"] = row.contract_enabled;
	e["tests_required"] = row.tests_required;
	e["ontime_tests_required"] = row.ontime_tests_required;
	e["conflux_flow"] = row.conflux_flow;
	e["deploy_notify"] = deploy_notify_json(row.deploy_notify);
	e["deploy_notification"] = notification_preference_json(row.deploy_notification);
	e["release_notification"] = notification_preference_json(row.release_notification);
	e["revisor_workflow"] = nullable(row.revisor_workflow);
	return e;
}

Json admin_json(const std::vector<ProjectCodeRow>& rows, const std::map<std::string, std::vector<std::string>>& renamed_from,
	const std::optional<RevisorStates>& revisor) {
	Json entries = Json::array();
	for (const auto& row : rows) {
		auto e = admin_row_json(row);
		const RevisorState* state = nullptr;
		static const RevisorState kUnregistered;
		if (revisor) {
			const auto found = revisor->find(row.code);
			state = found == revisor->end() ? &kUnregistered : &found->second;
			//登録が分かったときは、写し (保存値) でなく Revisor の値を見せる
			e["revisor_workflow"] = nullable(state->workflow);
		}
		e["added_by"] = row.added_by;
		e["updated_at"] = row.updated_at;
		e["github_issue_workflow"] = row.github_issue_workflow;
		e["public_issues"] = row.public_issues;
		Json renamed = Json::array();
		if (const auto found = renamed_from.find(row.code); found != renamed_from.end()) {
			for (const auto& code : found->second) renamed.push_back(code);
		}
		e["renamed_from"] = std::move(renamed);
		//チーム・関係会社は組織の登録簿があれば org::add_assignments が埋める
		e["teams"] = Json::array();
		e["subsidiaries"] = Json::array();
		e["revisor"] = state ? Json{{"registered", state->registered}, {"workflow", nullable(state->workflow)}} : Json(nullptr);
		entries.push_back(std::move(e));
	}
	Json out = Json::object();
	out["entries"] = std::move(entries);
	out["teams"] = Json::array();
	out["subsidiaries"] = Json::array();
	out["revisor_available"] = revisor.has_value();
	return out;
}

Json origin_view_json(const ProjectCodeRow& row) {
	const std::string origin = lapilli::text::js_trim(row.repo_origin.value_or(""));
	Json out = Json::object();
	out["code"] = row.code;
	out["repo_origin"] = owner_repo_from_origin(origin) ? Json(origin) : Json(nullptr);
	return out;
}

std::string clip_project_code_list(std::string_view value, long long max_length) {
	if (max_length <= 0) return {};
	if (static_cast<long long>(lapilli::text::js_length(value)) <= max_length) return std::string(value);
	const std::string suffix = "\n…(一覧の一部を省略)";
	const auto suffix_length = static_cast<long long>(lapilli::text::js_length(suffix));
	if (suffix_length >= max_length) return lapilli::text::js_slice(suffix, 0, max_length);
	return lapilli::text::js_trim_end(lapilli::text::js_slice(value, 0, max_length - suffix_length)) + suffix;
}

} // namespace concordia::projects
