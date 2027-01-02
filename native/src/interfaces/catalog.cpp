// Domain: http-interface
#include "interfaces/catalog.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <string_view>

namespace concordia::interfaces {

const char* level_name(Level level) {
	switch (level) {
	case Level::Read: return "read";
	case Level::Write: return "write";
	case Level::Human: return "human";
	}
	return "";
}

std::optional<Level> parse_level(std::string_view text) {
	for (const auto level : {Level::Read, Level::Write, Level::Human}) {
		if (text == level_name(level)) return level;
	}
	return std::nullopt;
}

std::string Operation::tool_name() const {
	auto out = group + "_" + verb;
	std::replace(out.begin(), out.end(), '-', '_');
	return out;
}

std::vector<Field> Operation::fields() const {
	std::vector<Field> out;
	out.reserve(inputs.size());
	for (const auto& input : inputs) out.push_back(input.field);
	return out;
}

const Operation* find_operation(std::string_view name) {
	const auto it = std::find_if(catalog().begin(), catalog().end(), [&](const Operation& operation) { return operation.name() == name; });
	return it == catalog().end() ? nullptr : &*it;
}

std::vector<std::string> groups() {
	std::vector<std::string> out;
	for (const auto& operation : catalog()) {
		if (!operation.web_only.empty()) continue;	//鍵にも CLI にも出ない
		if (std::find(out.begin(), out.end(), operation.group) == out.end()) out.push_back(operation.group);
	}
	return out;
}

namespace {

std::string plain_text(const Json& value) { return value.is_string() ? value.get<std::string>() : lapilli::json::stringify(value); }

std::vector<std::string_view> pieces(std::string_view path) {
	std::vector<std::string_view> out;
	std::size_t start = 0;
	while (start <= path.size()) {
		const auto end = std::min(path.find('/', start), path.size());
		out.push_back(path.substr(start, end - start));
		start = end + 1;
	}
	return out;
}

bool path_matches(const std::string& pattern, std::string_view path) {
	const auto wanted = pieces(pattern);
	const auto given = pieces(path);
	if (wanted.size() != given.size()) return false;
	for (std::size_t i = 0; i < wanted.size(); ++i) {
		if (wanted[i].starts_with(':') ? given[i].empty() : wanted[i] != given[i]) return false;
	}
	return true;
}

bool declares(const Operation& operation, Where where, const std::string& name) {
	return std::any_of(operation.inputs.begin(), operation.inputs.end(), [&](const Input& input) { return input.where == where && input.field.name == name; });
}

//いつも送る欄はその値のとき、それ以外は宣言した欄だけ
bool body_matches(const Operation& operation, const std::string& text) {
	const auto expects = std::any_of(operation.inputs.begin(), operation.inputs.end(), [](const Input& input) { return input.where == Where::Body; });
	if (text.empty()) return operation.fixed_body.is_null();
	const auto body = lapilli::json::try_parse(text);
	if (!body || !body->is_object()) return false;
	if (!expects && operation.fixed_body.is_null()) return body->empty();
	if (!operation.fixed_body.is_null()) {
		for (const auto& [name, value] : operation.fixed_body.items()) {
			if (!body->contains(name) || body->at(name) != value) return false;
		}
	}
	return std::all_of(body->items().begin(), body->items().end(), [&](const auto& item) {
		return declares(operation, Where::Body, item.key()) || (!operation.fixed_body.is_null() && operation.fixed_body.contains(item.key()));
	});
}

} // namespace

Call call_of(const Operation& operation, const Json& input) {
	Call out;
	out.method = operation.method;
	std::string query;
	Json body = operation.fixed_body.is_null() ? Json::object() : operation.fixed_body;
	bool has_body = operation.method != "GET";
	std::vector<std::pair<std::string, std::string>> replaced;
	for (const auto& [where, field] : operation.inputs) {
		if (!input.contains(field.name)) continue;
		const auto& value = input.at(field.name);
		if (where == Where::Path) replaced.emplace_back(":" + field.name, lapilli::url::encode_uri_component(plain_text(value)));
		else if (where == Where::Body) body[field.name] = value;
		else query += (query.empty() ? "?" : "&") + field.name + "=" + lapilli::url::encode_uri_component(plain_text(value));
	}
	for (const auto& piece : pieces(operation.path)) {
		if (piece.empty()) continue;
		const auto found = std::find_if(replaced.begin(), replaced.end(), [&](const auto& pair) { return pair.first == piece; });
		out.path += "/" + (found == replaced.end() ? std::string(piece) : found->second);
	}
	out.path += query;
	if (has_body) out.body = std::move(body);
	return out;
}

const Operation* match_operation(const lapilli::http::ServerRequest& request) {
	const std::string method = request.method == "HEAD" ? "GET" : request.method;
	const auto query = lapilli::url::parse_query(request.query);
	for (const auto& operation : catalog()) {
		if (operation.method != method || !path_matches(operation.path, request.path)) continue;
		const bool known = std::all_of(query.begin(), query.end(), [&](const auto& pair) { return declares(operation, Where::Query, pair.first); });
		if (known && body_matches(operation, method == "GET" ? std::string() : request.body)) return &operation;
	}
	return nullptr;
}

std::string catalog_markdown() {
	const auto cell = [](bool yes) { return yes ? "○" : "—"; };
	std::string out = "| 操作 | 段 | 口 | 中身 | CLI | MCP | Web |\n|---|---|---|---|---|---|---|\n";
	for (const auto& operation : catalog()) {
		out += "| `" + operation.name() + "` | " + level_name(operation.level) + " | `" + operation.method + " " + operation.path + "` | " + operation.summary +
			(operation.web_only.empty() ? "" : "。" + operation.web_only) + " | " + cell(operation.web_only.empty()) + " | " +
			cell(operation.level != Level::Human && operation.web_only.empty()) + " | ○ |\n";
	}
	return out;
}

bool offered_to_assistant(const Operation& operation) {
	//  goals は同じ機械のサービスだけ、cases の書く側と提案の一覧は管理トークンだけの口で、必ず断られる
	//  desk.submit は人の承認を待たずに台帳へ、prs.submit は審査へ進む。AI が頼まれた作業は、必ず提案 (work.propose) にする
	static constexpr std::array<std::string_view, 7> kWithheld = {"goals.list", "goals.get", "cases.create", "cases.update-step", "proposals.list", "desk.submit", "prs.submit"};
	return operation.level != Level::Human && operation.web_only.empty() && std::find(kWithheld.begin(), kWithheld.end(), operation.name()) == kWithheld.end();
}

} // namespace concordia::interfaces
