// Domain: gen5-flow
#include "gen5/project_config.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <cctype>
#include <cstdint>
#include <regex>
#include <set>

namespace concordia::gen5 {

namespace {

using lapilli::Json;

[[noreturn]] void fail(const std::string& path, const std::string& message) {
	throw ProjectsConfigError(std::string("Invalid ") + kProjectsEnv + ": " + (path.empty() ? "(全体)" : path) + " " + message);
}

bool is_project_code(const std::string& value) {
	static const std::regex re("[A-Za-z0-9][A-Za-z0-9._-]{0,63}");
	return std::regex_match(value, re);
}

//Node の path.isAbsolute (動かしている OS の規則)
bool is_absolute(const std::string& path) {
#ifdef _WIN32
	if (!path.empty() && (path[0] == '/' || path[0] == '\\')) return true;
	return path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
#else
	return !path.empty() && path[0] == '/';
#endif
}

void only_keys(const Json& object, const std::set<std::string>& allowed, const std::string& path) {
	for (const auto& [key, value] : object.items()) {
		(void)value;
		if (!allowed.count(key)) fail(path, "知らない項目 " + key);
	}
}

const Json* field(const Json& object, const char* key) {
	const auto it = object.find(key);
	return it == object.end() ? nullptr : &*it;
}

std::string string_field(const Json& value, const std::string& path, std::size_t min, std::size_t max, bool trim) {
	if (!value.is_string()) fail(path, "文字列ではありません");
	std::string text = value.get<std::string>();
	if (trim) text = lapilli::text::js_trim(text);
	const std::size_t length = lapilli::text::js_length(text);
	if (length < min) fail(path, "が短すぎます");
	if (length > max) fail(path, "が長すぎます");
	return text;
}

ReplayConfig parse_replay(const Json& value, const std::string& path) {
	if (!value.is_object()) fail(path, "オブジェクトではありません");
	only_keys(value, {"command", "args", "cwd", "timeout_minutes"}, path);
	ReplayConfig replay;
	const Json* command = field(value, "command");
	if (!command) fail(path + ".command", "は必須です");
	replay.command = string_field(*command, path + ".command", 1, 500, true);
	if (const Json* args = field(value, "args")) {
		if (!args->is_array()) fail(path + ".args", "配列ではありません");
		if (args->size() > 64) fail(path + ".args", "が多すぎます");
		for (std::size_t i = 0; i < args->size(); ++i) {
			replay.args.push_back(string_field((*args)[i], path + ".args." + std::to_string(i), 0, 2000, false));
		}
	}
	const Json* cwd = field(value, "cwd");
	if (!cwd) fail(path + ".cwd", "は必須です");
	replay.cwd = string_field(*cwd, path + ".cwd", 1, SIZE_MAX, false);
	if (!is_absolute(replay.cwd)) fail(path + ".cwd", "cwd は絶対パス");
	if (const Json* timeout = field(value, "timeout_minutes")) {
		if (!timeout->is_number_integer()) fail(path + ".timeout_minutes", "整数ではありません");
		const auto minutes = timeout->get<long long>();
		if (minutes < 1 || minutes > 24 * 60) fail(path + ".timeout_minutes", "は 1〜1440 です");
		replay.timeout_minutes = static_cast<int>(minutes);
	}
	return replay;
}

ProjectConfig parse_project(const Json& value, const std::string& path) {
	if (!value.is_object()) fail(path, "オブジェクトではありません");
	only_keys(value, {"conflux_project", "praeforma_project", "ux_sources", "actio_assignee", "replay"}, path);
	ProjectConfig project;
	const Json* conflux = field(value, "conflux_project");
	if (!conflux || !conflux->is_string() || !is_project_code(conflux->get<std::string>())) fail(path + ".conflux_project", "の形式が不正です");
	project.conflux_project = conflux->get<std::string>();
	const Json* praeforma = field(value, "praeforma_project");
	if (!praeforma) fail(path + ".praeforma_project", "は必須です");
	project.praeforma_project = string_field(*praeforma, path + ".praeforma_project", 1, 64, false);
	if (const Json* ux = field(value, "ux_sources")) {
		if (!ux->is_array()) fail(path + ".ux_sources", "配列ではありません");
		if (ux->size() > 20) fail(path + ".ux_sources", "が多すぎます");
		for (std::size_t i = 0; i < ux->size(); ++i) {
			project.ux_sources.push_back(string_field((*ux)[i], path + ".ux_sources." + std::to_string(i), 1, 500, false));
		}
	}
	if (const Json* assignee = field(value, "actio_assignee"); assignee && !assignee->is_null()) {
		project.actio_assignee = string_field(*assignee, path + ".actio_assignee", 1, 200, false);
	}
	if (const Json* replay = field(value, "replay"); replay && !replay->is_null()) project.replay = parse_replay(*replay, path + ".replay");
	return project;
}

} // namespace

ProjectsConfig parse_projects_config(const std::optional<std::string>& value) {
	if (!value) return {};
	const std::string raw = lapilli::text::js_trim(*value);
	if (raw.empty()) return {};
	auto parsed = lapilli::json::try_parse(raw);
	if (!parsed) throw ProjectsConfigError(std::string("Invalid ") + kProjectsEnv + ": JSON として読めません");
	if (!parsed->is_object()) fail("", "オブジェクトではありません");
	ProjectsConfig out;
	for (const auto& [code, project] : parsed->items()) {
		if (!is_project_code(code)) fail(code, "プロジェクトコードの形式が不正です");
		out.emplace(code, parse_project(project, code));
	}
	return out;
}

} // namespace concordia::gen5
