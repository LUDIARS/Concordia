// Domain: daily-goal-run
// @spec デイリーゴール (WM-2) / 流れ / 2. ゴール・受入条件を読み取り、欠けていれば定義してもらう
#include "daily_goals/reading.hpp"

#include "desk/policy.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <initializer_list>
#include <map>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_trim;
using lapilli::text::js_trim_start;

enum class Section { project, goal, acceptance, permissions, task };
struct Keyed {
	Section section;
	std::string rest;
};

struct Heading {
	std::string_view word;
	Section section;
};
constexpr std::array<Heading, 14> kHeadings = {{{"プロジェクト", Section::project}, {"project", Section::project}, {"ゴール", Section::goal}, {"goal", Section::goal},
	{"受入条件", Section::acceptance}, {"受け入れ条件", Section::acceptance}, {"acceptance", Section::acceptance}, {"許可", Section::permissions}, {"permissions", Section::permissions},
	{"permission", Section::permissions}, {"tasks", Section::task}, {"task", Section::task}, {"actio", Section::task}, {"タスク", Section::task}}};

struct Word {
	std::string_view word;
	Permission permission;
};
constexpr std::array<Word, 11> kWords = {{{"マージ", kMerge}, {"merge", kMerge}, {"テスト", kTest}, {"test", kTest}, {"tests", kTest}, {"サービス操作", kService}, {"サービス", kService},
	{"service", kService}, {"反映", kDeploy}, {"デプロイ", kDeploy}, {"deploy", kDeploy}}};

constexpr std::string_view kActio = "actio:";

//先頭が words のどれかなら、その長さ
std::size_t prefix_of(std::string_view text, std::initializer_list<std::string_view> words) {
	for (const auto word : words) {
		if (text.starts_with(word)) return word.size();
	}
	return 0;
}

//JS の \s と separators で区切る。空の区間は落とす
std::vector<std::string> split_words(std::string_view text, std::u32string_view separators) {
	std::vector<std::string> out;
	std::u32string word;
	const auto flush = [&] {
		if (!word.empty()) out.push_back(shared::from_code_points(word));
		word.clear();
	};
	for (const char32_t c : shared::to_code_points(text)) {
		if (desk::is_js_space(c) || separators.find(c) != std::u32string_view::npos) flush();
		else word.push_back(c);
	}
	flush();
	return out;
}

std::string without_actio(const std::string& id) { return lapilli::text::ascii_iequals(id.substr(0, kActio.size()), kActio) ? id.substr(kActio.size()) : id; }

//JS の split(/\r?\n/)
std::vector<std::string> lines_of(std::string_view text) {
	auto lines = lapilli::text::split(text, '\n');
	for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
		if (lines[i].ends_with('\r')) lines[i].pop_back();
	}
	return lines;
}

//見出しの行。値に行の区切りの字が残っていれば見出しとしない (正規表現の . が当たらない)
std::optional<Keyed> keyed_line(const std::string& raw) {
	const auto line = js_trim(raw);
	for (const auto& [word, section] : kHeadings) {
		if (!lapilli::text::ascii_iequals(std::string_view(line).substr(0, word.size()), word)) continue;
		const auto after = js_trim_start(std::string_view(line).substr(word.size()));
		const auto colon = prefix_of(after, {":", "："});
		if (colon == 0) continue;
		const auto rest = js_trim(std::string_view(after).substr(colon));
		if (rest.find('\r') != std::string::npos || rest.find("\xE2\x80\xA8") != std::string::npos || rest.find("\xE2\x80\xA9") != std::string::npos) continue;
		return Keyed{section, rest};
	}
	return std::nullopt;
}

//行頭の「- 」「1. 」などを落とす
std::string without_bullet(const std::string& item) {
	auto length = prefix_of(item, {"-", "*", "・", "•"});
	if (length == 0) {
		std::size_t digits = 0;
		while (digits < item.size() && item[digits] >= '0' && item[digits] <= '9') ++digits;
		const auto mark = digits == 0 ? 0 : prefix_of(std::string_view(item).substr(digits), {".", ")", "．", "）"});
		length = mark == 0 ? 0 : digits + mark;
	}
	return js_trim(std::string_view(item).substr(length));
}

std::string quote_form(std::string_view text) { return js_trim(desk::js_collapse_spaces(shared::nfkc(text))); }

std::string trimmed(const std::optional<std::string>& value) { return js_trim(value.value_or("")); }

} // namespace

bool is_no_goal_post(std::string_view text) {
	auto value = shared::to_code_points(shared::nfkc(text));
	std::erase_if(value, [](char32_t c) { return desk::is_js_space(c); });
	const auto strip = [&value] {
		const auto keep = [](char32_t c) { return !shared::is_punctuation_or_symbol(c) && !desk::is_js_space(c); };
		value.erase(std::find_if(value.rbegin(), value.rend(), keep).base(), value.end());
		value.erase(value.begin(), std::find_if(value.begin(), value.end(), keep));
	};
	strip();
	for (int i = 0; i < 3; ++i) {
		//長い順に見る (正規表現の一番左の一致と同じ)
		const auto suffixes = {std::u32string_view(U"とします"), std::u32string_view(U"にします"), std::u32string_view(U"でした"), std::u32string_view(U"です"), std::u32string_view(U"で")};
		const auto found = std::find_if(suffixes.begin(), suffixes.end(), [&](std::u32string_view suffix) { return value.ends_with(suffix); });
		if (found == suffixes.end()) break;
		value.resize(value.size() - found->size());
		strip();
	}
	return value == U"目標なし" || value == U"目標無し";
}

bool is_structured_post(std::string_view text) {
	const auto lines = lines_of(text);
	return std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
		const auto keyed = keyed_line(line);
		return keyed && (keyed->section == Section::project || keyed->section == Section::goal || keyed->section == Section::acceptance);
	});
}

Permissions parse_permission_words(std::string_view value) {
	Permissions out{};
	for (const auto& word : split_words(value, U",、，/／")) {
		for (const auto& [name, permission] : kWords) {
			if (lapilli::text::ascii_iequals(word, name)) out[permission] = true;
		}
	}
	return out;
}

Extracted parse_structured_post(std::string_view text) {
	std::map<Section, std::vector<std::string>> sections;
	std::vector<std::string>* current = nullptr;
	for (const auto& line : lines_of(text)) {
		if (auto keyed = keyed_line(line)) {
			current = &sections[keyed->section];
			current->clear();
			if (!keyed->rest.empty()) current->push_back(std::move(keyed->rest));
		} else if (const auto value = js_trim(line); current && !value.empty()) {
			current->push_back(value);
		}
	}
	Extracted out;
	if (const auto& lines = sections[Section::project]; !lines.empty()) {
		out.project = lines.front();
		out.quotes["project"] = lines.front();
	}
	if (const auto& lines = sections[Section::goal]; !lines.empty()) {
		out.goal_text = lapilli::text::js_join(lines, "\n");
		out.quotes["goalText"] = lines.front();
	}
	for (const auto& line : sections[Section::acceptance]) {
		for (const auto& part : lapilli::text::js_split(line, ";")) {
			for (const auto& piece : lapilli::text::js_split(part, "；")) {
				const auto item = without_bullet(js_trim(piece));
				if (item.empty()) continue;
				out.quotes["acceptance." + std::to_string(out.acceptance.size())] = item;
				out.acceptance.push_back(item);
			}
		}
	}
	const auto words = lapilli::text::js_join(sections[Section::permissions], " ");
	out.permissions = parse_permission_words(words);
	for (std::size_t i = 0; i < out.permissions.size(); ++i) {
		if (out.permissions[i]) out.quotes["permissions." + std::string(kPermissionKeys[i])] = words;
	}
	for (const auto& id : split_words(lapilli::text::js_join(sections[Section::task], " "), U",、;")) {
		if (const auto bare = without_actio(id); !bare.empty()) out.task_ids.push_back(bare);
	}
	out.task_ids = distinct(out.task_ids);
	return out;
}

Guarded guard_extraction(std::string_view text, const Extracted& raw) {
	const auto body = quote_form(text);
	Guarded out;
	const auto grounded = [&](const std::string& field) -> std::optional<Json> {
		const auto it = raw.quotes.find(field);
		if (it == raw.quotes.end() || !it->is_string()) return std::nullopt;
		const auto quote = quote_form(it->get<std::string>());
		return !quote.empty() && body.find(quote) != std::string::npos ? std::optional<Json>(*it) : std::nullopt;
	};
	const auto keep = [&](const std::string& field, const std::optional<std::string>& value) -> std::optional<std::string> {
		const auto text_value = trimmed(value);
		if (text_value.empty()) return std::nullopt;
		const auto quote = grounded(field);
		if (!quote) {
			out.dropped.push_back(field);
			return std::nullopt;
		}
		out.extracted.quotes[field] = *quote;
		return text_value;
	};
	out.extracted.project = keep("project", raw.project);
	out.extracted.goal_text = keep("goalText", raw.goal_text);
	for (std::size_t i = 0; i < raw.acceptance.size(); ++i) {
		const auto item = js_trim(raw.acceptance[i]);
		if (item.empty()) continue;
		const auto field = "acceptance." + std::to_string(i);
		if (const auto quote = grounded(field)) {
			out.extracted.quotes["acceptance." + std::to_string(out.extracted.acceptance.size())] = *quote;
			out.extracted.acceptance.push_back(item);
		} else {
			out.dropped.push_back(field);
		}
	}
	for (std::size_t i = 0; i < raw.permissions.size(); ++i) {
		if (!raw.permissions[i]) continue;
		const auto field = "permissions." + std::string(kPermissionKeys[i]);
		if (const auto quote = grounded(field)) {
			out.extracted.permissions[i] = true;
			out.extracted.quotes[field] = *quote;
		} else {
			out.dropped.push_back(field);
		}
	}
	std::vector<std::string> ids;
	for (const auto& id : raw.task_ids) {
		if (const auto bare = without_actio(js_trim(id)); !bare.empty()) ids.push_back(bare);
	}
	for (const auto& id : distinct(ids)) {
		if (body.find(id) != std::string::npos) out.extracted.task_ids.push_back(id);
		else out.dropped.push_back("actio:" + id);
	}
	return out;
}

DraftDecision evaluate_draft(const std::optional<Extracted>& extracted, const std::optional<ProjectTarget>& resolved) {
	const auto source = extracted.value_or(Extracted{});
	const auto project = trimmed(source.project);
	CompleteGoal goal;
	goal.goal_text = trimmed(source.goal_text);
	for (const auto& item : source.acceptance) {
		if (const auto value = js_trim(item); !value.empty()) goal.acceptance.push_back(value);
	}
	goal.acceptance = distinct(goal.acceptance);
	DraftDecision out;
	if (project.empty() || !resolved) out.missing.emplace_back("project");
	if (goal.goal_text.empty()) out.missing.emplace_back("goal");
	if (goal.acceptance.empty()) out.missing.emplace_back("acceptance");
	if (!out.missing.empty() || !resolved) {
		out.project_unresolved = !project.empty() && !resolved;
		return out;
	}
	goal.project = resolved->project;
	goal.repo_path = resolved->repo_path;
	goal.task_ids = distinct(source.task_ids);
	goal.permissions = source.permissions;
	out.goal = std::move(goal);
	return out;
}

std::optional<std::string> refuse_confirmer(const Actor& actor, const Permissions& permissions) {
	if (actor.is_bot || actor.is_webhook || js_trim(actor.user_id).empty()) return "デイリーゴールは人間本人の投稿でだけ登録できます (bot・webhook は不可)。";
	if (!actor.can(staff::StaffCapability::session_spawn)) return "デイリーゴールを登録する権限 (セッションの起動) がありません。";
	if ((permissions[kMerge] || permissions[kDeploy]) && !actor.can(staff::StaffCapability::merge_pr)) return "マージ・反映を許可するには管理職以上の役職が必要です。許可範囲を見直してください。";
	return std::nullopt;
}

Capped cap_permissions(const Actor& actor, const Permissions& permissions) {
	Capped out{permissions, {}};
	if (actor.can(staff::StaffCapability::merge_pr)) return out;
	for (const auto key : {kMerge, kDeploy}) {
		if (out.permissions[key]) out.dropped.push_back(key);
		out.permissions[key] = false;
	}
	return out;
}

} // namespace concordia::daily_goals
