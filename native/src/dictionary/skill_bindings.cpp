// Domain: org-dictionary
// スキルの frontmatter の metadata.rwf (絵文字への割り当て) の読み取り。説明は skills.hpp。
// YAML は使われている書き方だけを読む (字下げの入れ子・「- 」の並び・[..]・引用符・裸の値)。ほかの書き方なら割り当て無しとみなす。
#include "dictionary/skills.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::dictionary {

namespace {

namespace text = lapilli::text;

struct Unreadable {};

std::size_t indent_of(const std::string& line) { return std::min(line.find_first_not_of(' '), line.size()); }

//引用符の値か裸の値。at は次の字へ進む。stops に当たれば裸の値は終わり
Json scalar(const std::string& source, std::size_t& at, std::string_view stops) {
	while (at < source.size() && source[at] == ' ') ++at;
	if (at < source.size() && (source[at] == '"' || source[at] == '\'')) {
		const char quote = source[at++];
		std::string out;
		for (; at < source.size(); ++at) {
			if (source[at] == quote) {
				if (quote == '"' || at + 1 >= source.size() || source[at + 1] != '\'') {
					++at;
					return out;
				}
				++at;
			} else if (quote == '"' && source[at] == '\\') {
				if (at + 1 >= source.size() || std::string_view("\"\\/").find(source[at + 1]) == std::string_view::npos) throw Unreadable{};
				++at;
			}
			out += source[at];
		}
		throw Unreadable{};
	}
	std::string out;
	for (; at < source.size() && stops.find(source[at]) == std::string_view::npos; ++at) {
		if (source[at] == '#' && (at == 0 || source[at - 1] == ' ')) break;
		out += source[at];
	}
	out = text::js_trim(out);
	if (out.find(": ") != std::string::npos || (!out.empty() && std::string_view("{}&*!|>@`%").find(out[0]) != std::string_view::npos)) throw Unreadable{};
	//文字列でない値 (真偽・数・空) は、割り当てでは無いものと同じ
	if (out.empty() || out == "~" || out == "null" || out == "true" || out == "false" || out.find_first_not_of("0123456789.") == std::string::npos) return nullptr;
	return out;
}

Json value_of(const std::string& source) {
	std::size_t at = 0;
	Json out;
	if (source[0] == '[') {
		out = Json::array();
		for (at = 1;; ++at) {
			while (at < source.size() && source[at] == ' ') ++at;
			if (at < source.size() && source[at] == ']') break;	//空か、終わりのカンマ
			out.push_back(scalar(source, at, ",]"));
			while (at < source.size() && source[at] == ' ') ++at;
			if (at >= source.size()) throw Unreadable{};
			if (source[at] == ']') break;
			if (source[at] != ',') throw Unreadable{};
		}
		++at;
	} else {
		out = scalar(source, at, "");
	}
	const auto tail = text::js_trim(source.substr(std::min(at, source.size())));
	if (!tail.empty() && tail[0] != '#') throw Unreadable{};
	return out;
}

struct Block {
	std::vector<std::string> lines;	//空の行と注釈は落としてある
	std::size_t row = 0;

	Json node(std::size_t indent) {
		Json out;
		while (row < lines.size() && indent_of(lines[row]) == indent) {
			auto& line = lines[row];
			if (line.compare(indent, 2, "- ") == 0) {
				if (!out.is_null() && !out.is_array()) throw Unreadable{};
				if (out.is_null()) out = Json::array();
				line[indent] = ' ';	//中身を 1 段深い塊として読む
				const auto inner = indent_of(line);
				const auto rest = line.substr(inner);
				if (is_entry(rest)) out.push_back(node(inner));
				else out.push_back(value_of(lines[row++].substr(inner)));
				continue;
			}
			const auto colon = line.find(':', indent);
			if (!is_entry(line.substr(indent)) || (!out.is_null() && !out.is_object())) throw Unreadable{};
			if (out.is_null()) out = Json::object();
			const auto key = text::js_trim(line.substr(indent, colon - indent));
			const auto rest = text::js_trim(line.substr(colon + 1));
			++row;
			if (!rest.empty() && rest[0] != '#') {
				out[key] = value_of(rest);
				if (row < lines.size() && indent_of(lines[row]) > indent) throw Unreadable{};	//続きの行
			} else if (row < lines.size() && (indent_of(lines[row]) > indent || (indent_of(lines[row]) == indent && lines[row].compare(indent, 2, "- ") == 0))) {
				out[key] = node(indent_of(lines[row]));
			} else {
				out[key] = nullptr;
			}
		}
		if (row < lines.size() && indent_of(lines[row]) > indent) throw Unreadable{};
		return out;
	}

	static bool is_entry(const std::string& rest) {
		const auto colon = rest.find(':');
		return colon != std::string::npos && colon > 0 && std::string_view("\"'[{").find(rest[0]) == std::string_view::npos &&
			(colon + 1 == rest.size() || rest[colon + 1] == ' ');
	}
};

Json text_or_null(const Json& item, const char* key) {
	if (!item.contains(key) || !item.at(key).is_string()) return nullptr;
	const auto value = text::js_trim(item.at(key).get<std::string>());
	return value.empty() ? Json(nullptr) : Json(value);
}

Json normalized(const Json& value) {
	Json out = Json::array();
	for (const auto& item : value.is_array() ? value : Json::array({value})) {
		if (!item.is_object() || !item.contains("emoji")) continue;
		Json emoji = Json::array();
		const auto& declared = item.at("emoji");
		for (const auto& entry : declared.is_array() ? declared : Json::array({declared})) {
			if (!entry.is_string()) continue;
			const Json trimmed = text::js_trim(entry.get<std::string>());
			if (trimmed != Json("") && std::find(emoji.begin(), emoji.end(), trimmed) == emoji.end()) emoji.push_back(trimmed);
		}
		if (emoji.empty()) continue;
		out.push_back(Json{{"emoji", std::move(emoji)}, {"action", text_or_null(item, "action")}, {"args", text_or_null(item, "args")},
			{"mode", item.contains("mode") && item.at("mode") == Json("headless") ? "headless" : "inject"}, {"model", text_or_null(item, "model")}, {"cwd", text_or_null(item, "cwd")}});
	}
	return out;
}

} // namespace

Json parse_skill_bindings(const std::string& frontmatter) {
	Block block;
	bool inside = false;
	for (auto line : text::split(frontmatter, '\n')) {
		if (line.ends_with('\r')) line.pop_back();
		const auto trimmed = text::js_trim(line);
		if (trimmed.empty() || trimmed[0] == '#') continue;
		if (indent_of(line) == 0) inside = trimmed == "metadata:" || trimmed.starts_with("metadata: #");
		else if (inside) block.lines.push_back(std::move(line));
	}
	if (block.lines.empty()) return Json::array();
	try {
		const auto metadata = block.node(indent_of(block.lines[0]));
		return metadata.is_object() && metadata.contains("rwf") && !metadata.at("rwf").is_null() ? normalized(metadata.at("rwf")) : Json::array();
	} catch (const Unreadable&) {
		return Json::array();
	}
}

} // namespace concordia::dictionary
