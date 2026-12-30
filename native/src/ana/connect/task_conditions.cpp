// Domain: ana-engine
#include "ana/connect/task_conditions.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>

namespace concordia::ana {

namespace {

constexpr std::string_view kBlank = " \t\r";

std::string_view trimmed(std::string_view text) {
	const auto first = text.find_first_not_of(kBlank);
	if (first == std::string_view::npos) return {};
	return text.substr(first, text.find_last_not_of(kBlank) - first + 1);
}

std::vector<std::string_view> lines_of(std::string_view text) {
	std::vector<std::string_view> out;
	for (std::size_t at = 0; at <= text.size();) {
		const auto end = std::min(text.find('\n', at), text.size());
		out.push_back(text.substr(at, end - at));
		at = end + 1;
	}
	return out;
}

//"- x" "* x" "+ x" "1. x" "1) x" の x
std::optional<std::string_view> list_item(std::string_view line) {
	std::size_t marker = 0;
	if (!line.empty() && (line[0] == '-' || line[0] == '*' || line[0] == '+')) {
		marker = 1;
	} else {
		while (marker < line.size() && std::isdigit(static_cast<unsigned char>(line[marker]))) ++marker;
		if (marker == 0 || marker >= line.size() || (line[marker] != '.' && line[marker] != ')')) return std::nullopt;
		++marker;
	}
	if (marker >= line.size() || line[marker] != ' ') return std::nullopt;
	auto body = trimmed(line.substr(marker));
	if (body.starts_with("[ ] ")) body = trimmed(body.substr(4));
	if (body.empty()) return std::nullopt;
	return body;
}

enum class Section { none, criteria, preconditions, other };

Section section_named(std::string_view title) {
	constexpr std::array<std::string_view, 5> criteria{"完了条件", "受入条件", "受け入れ条件", "事後条件", "acceptance criteria"};
	constexpr std::array<std::string_view, 3> preconditions{"前提", "前提条件", "preconditions"};
	const auto name = lapilli::text::ascii_lower(std::string(title));
	//「完了条件 (確認できる形で)」は同じ名前、「前提が崩れたとき」は別の名前
	const auto names = [&name](std::string_view known) {
		if (!name.starts_with(known)) return false;
		const auto rest = std::string_view(name).substr(known.size());
		return rest.empty() || rest.starts_with(' ') || rest.starts_with('(') || rest.starts_with("（") || rest.starts_with(':') || rest.starts_with("：");
	};
	if (std::ranges::any_of(criteria, names)) return Section::criteria;
	if (std::ranges::any_of(preconditions, names)) return Section::preconditions;
	return Section::other;
}

struct LabelView {
	std::string_view title;
	std::string_view rest;
};
//"# 見出し" か "名前:" (後ろに文があれば rest)
std::optional<LabelView> label_of(std::string_view line) {
	if (line.starts_with('#')) {
		const auto title = trimmed(line.substr(std::min(line.find_first_not_of('#'), line.size())));
		return LabelView{title, {}};
	}
	const auto half = line.find(':');
	const auto full = line.find("：");
	const auto at = std::min(half, full);
	if (at == std::string_view::npos || at == 0) return std::nullopt;
	return LabelView{trimmed(line.substr(0, at)), trimmed(line.substr(at + (at == half ? 1 : std::string_view("：").size())))};
}

//Actio が requirements に書き足す、条件でない決まった行
bool is_actio_note(std::string_view line) {
	return line.starts_with("精査:") || line.starts_with("確認理由:") || (line.starts_with("Pf ") && line.find(" / version ") != std::string_view::npos);
}

} // namespace

std::string normalize_task_text(std::string_view text) {
	std::string out;
	std::size_t blank_lines = 0;
	for (const auto raw : lines_of(text)) {
		const auto body = trimmed(raw);
		if (body.empty()) {
			++blank_lines;
			continue;
		}
		if (!out.empty()) out.append(blank_lines + 1, '\n');
		blank_lines = 0;
		std::string line(raw.substr(0, raw.find_last_not_of(kBlank) + 1));
		const auto mark = std::min(line.find("[x] "), line.find("[X] "));
		if (mark != std::string::npos && list_item(body) && line.find_first_not_of(" \t-*+0123456789.)") == mark) line[mark + 1] = ' ';
		out += line;
	}
	return out;
}

TaskConditions read_task_conditions(std::string_view normalized, ConditionScope scope) {
	const bool whole = scope == ConditionScope::whole;
	TaskConditions out;
	Section section = Section::none;
	std::string* open_item = nullptr;	//字下げした続きの行を足す項目
	bool headed_criteria = false;
	bool loose_items = false;
	bool loose_text = false;
	const auto add = [&open_item](std::vector<std::string>& list, std::string_view body) {
		list.emplace_back(body);
		open_item = &list.back();
	};
	for (const auto raw : lines_of(normalized)) {
		const auto line = trimmed(raw);
		if (line.empty()) continue;
		if (open_item != nullptr && (raw.front() == ' ' || raw.front() == '\t')) {
			*open_item += "\n" + std::string(line);
			continue;
		}
		open_item = nullptr;
		if (const auto item = list_item(line)) {
			if (section == Section::criteria || (section == Section::none && whole)) add(out.criteria, *item);
			else if (section == Section::preconditions) add(out.preconditions, *item);
			loose_items |= section == Section::none || section == Section::other;
			continue;
		}
		if (whole && is_actio_note(line)) continue;
		if (const auto label = label_of(line)) {
			const auto named = section_named(label->title);
			if (label->rest.empty()) {
				section = named;
				headed_criteria |= named == Section::criteria;
				loose_text |= named == Section::other;
				continue;
			}
			if (named == Section::criteria) add(out.criteria, label->rest);
			if (named == Section::preconditions) add(out.preconditions, label->rest);
			if (named != Section::other) continue;
		}
		if (section == Section::criteria || section == Section::preconditions) out.ambiguous = true;
		else loose_text = true;
	}
	//条件の欄では、名の付いた条件と名の無い箇条書きが混ざる・条件と読めない文が残るなら、どちらが条件かを決められない
	if (whole) out.ambiguous |= headed_criteria ? loose_items : loose_text;
	return out;
}

} // namespace concordia::ana
