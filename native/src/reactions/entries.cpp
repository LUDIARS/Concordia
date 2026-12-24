// Domain: chat-platforms
// @spec Reaction Workflow — リアクション駆動の処理ディスパッチ / 1. 絵文字 → スキル 写像 / 1-a. 解決順と保存先
// 絵文字への割り当ての検査・引き当て・移行。説明は entries.hpp。
#include "reactions/entries.hpp"

#include "dictionary/skills.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace concordia::reactions {

namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 7> kBuiltinOnly = {"ok", "ng", "powershell-run", "force-enter", "channel-rename", "submit-pr", "list-local-prs"};

std::string trimmed(const Json& item, const char* key) {
	const auto it = item.find(key);
	return it != item.end() && it->is_string() ? lapilli::text::js_trim(it->get<std::string>()) : std::string();
}

void copy_trimmed(Json& out, const Json& item, const char* key) {
	if (auto value = trimmed(item, key); !value.empty()) out[key] = std::move(value);
}

Json normalize_entry(const Json& item) {
	if (!item.is_object()) return nullptr;
	const auto emoji = trimmed(item, "emoji");
	if (emoji.empty() || is_reserved_non_action(emoji) || is_knowledge_emoji(emoji)) return nullptr;
	if (item.contains("kind") && item.at("kind") == Json("skill")) {
		const auto skill = trimmed(item, "skill");
		if (!dictionary::is_safe_skill_name(skill)) return nullptr;
		Json out{{"kind", "skill"}, {"emoji", emoji}, {"skill", skill}, {"mode", item.contains("mode") && item.at("mode") == Json("headless") ? "headless" : "inject"}};
		if (item.contains("args") && item.at("args").is_string() && item.at("args").get<std::string>().find_first_of(std::string("\r\n\0", 3)) == std::string::npos) copy_trimmed(out, item, "args");
		copy_trimmed(out, item, "model");
		copy_trimmed(out, item, "cwd");
		if (item.contains("action") && item.at("action").is_string() && find_action(item.at("action").get<std::string>())) out["action"] = item.at("action");
		copy_trimmed(out, item, "label");
		return out;
	}
	if (!item.contains("prompt") || !item.at("prompt").is_string()) return nullptr;
	Json out{{"emoji", emoji}, {"label", item.contains("label") && item.at("label").is_string() ? item.at("label") : Json("")}, {"prompt", item.at("prompt")}};
	copy_trimmed(out, item, "model");
	copy_trimmed(out, item, "cwd");
	return out;
}

fs::path path_of(const std::string& value) { return fs::path(std::u8string(value.begin(), value.end())); }

bool is_reserved_for_seed(std::string_view emoji) {
	return is_reserved_non_action(emoji) || reserved_answer(emoji) || is_powershell_emoji(emoji) || is_knowledge_emoji(emoji);
}

} // namespace

bool is_skill_entry(const Json& entry) { return entry.contains("kind") && entry.at("kind") == Json("skill"); }

Json normalize_entries(const Json& parsed) {
	Json out = Json::array();
	if (!parsed.is_array()) return out;
	for (const auto& item : parsed) {
		if (auto entry = normalize_entry(item); !entry.is_null()) out.push_back(std::move(entry));
	}
	return out;
}

const Json* match_skill(const Json& entries, std::string_view emoji) {
	const auto target = normalize_emoji(emoji);
	if (target.empty()) return nullptr;
	for (const auto& entry : entries) {
		if (is_skill_entry(entry) && normalize_emoji(entry.at("emoji").get_ref<const std::string&>()) == target) return &entry;
	}
	return nullptr;
}

const Json* match_prompt(const Json& entries, std::string_view emoji) {
	const Json target = lapilli::text::js_trim(emoji);
	for (const auto& entry : entries) {
		if (!is_skill_entry(entry) && entry.at("emoji") == target) return &entry;
	}
	return nullptr;
}

const Json* find_skill_for_action(const Json& entries, std::string_view action) {
	for (const auto& entry : entries) {
		if (is_skill_entry(entry) && entry.contains("action") && entry.at("action") == Json(action)) return &entry;
	}
	return nullptr;
}

bool is_builtin_only(std::string_view action) { return std::find(kBuiltinOnly.begin(), kBuiltinOnly.end(), action) != kBuiltinOnly.end(); }

Json without_skill(const Json& existing, std::string_view emoji) {
	const auto target = normalize_emoji(emoji);
	Json out = Json::array();
	for (const auto& entry : existing) {
		if (!is_skill_entry(entry) || normalize_emoji(entry.at("emoji").get_ref<const std::string&>()) != target) out.push_back(entry);
	}
	return out;
}

Json merge_skills(const Json& existing, const Json& incoming) {
	Json out = existing;
	for (const auto& entry : incoming) out = without_skill(out, entry.at("emoji").get_ref<const std::string&>());
	for (const auto& entry : incoming) out.push_back(entry);
	return out;
}

const Json& presets() {
	static const Json kPresets = Json::array({
		Json{{"kind", "skill"}, {"emoji", "🧠"}, {"skill", "context-report"}, {"mode", "inject"}, {"cwd", "repo"}, {"action", "context"}, {"label", "現在地の確認"}},
		Json{{"kind", "skill"}, {"emoji", "👋"}, {"skill", "handoff"}, {"mode", "inject"}, {"cwd", "repo"}, {"action", "handoff-document"}, {"label", "引き継ぎ資料"}}});
	return kPresets;
}

Json add_missing_presets(const Json& existing, const std::function<bool(const std::string&)>& available) {
	std::set<std::string> occupied;
	for (const auto& entry : existing) occupied.insert(normalize_emoji(entry.at("emoji").get_ref<const std::string&>()));
	Json out = existing;
	for (const auto& preset : presets()) {
		if (available(preset.at("skill").get<std::string>()) && !occupied.contains(normalize_emoji(preset.at("emoji").get_ref<const std::string&>()))) out.push_back(preset);
	}
	return out;
}

Json build_seed(const Json& skills) {
	//組み込みの絵文字の操作は権限の判定の正本なので、スキルの宣言より優先する
	std::vector<std::pair<std::string, std::string>> builtin;	//揃えた絵文字 → 操作
	for (const auto& action : actions()) {
		if (is_builtin_only(action.name)) continue;
		for (const auto emoji : action.emoji) builtin.emplace_back(normalize_emoji(emoji), action.name);
	}
	Json entries = Json::array();
	Json notes = Json::array();
	Json added = Json::array();
	std::set<std::string> covered;
	for (const auto& skill : skills) {
		const auto name = skill.at("name").get<std::string>();
		for (const auto& binding : skill.at("rwf")) {
			const auto declared = binding.at("action").is_string() ? binding.at("action").get<std::string>() : std::string();
			const bool known = find_action(declared) != nullptr;
			if (!declared.empty() && !known) notes.push_back("unknown action \"" + declared + "\" declared by skill " + name);
			for (const auto& item : binding.at("emoji")) {
				const auto emoji = item.get<std::string>();
				if (is_reserved_for_seed(emoji)) {
					notes.push_back("reserved emoji " + emoji + " skipped (skill " + name + ")");
					continue;
				}
				const auto key = normalize_emoji(emoji);
				if (key.empty() || covered.contains(key)) continue;
				const auto row = std::find_if(builtin.begin(), builtin.end(), [&key](const auto& pair) { return pair.first == key; });
				if (row != builtin.end() && known && declared != row->second) {
					notes.push_back("emoji " + emoji + " (skill " + name + ") declares action " + declared + ", but builtin action is " + row->second + " — skipped");
					continue;
				}
				const auto action = row != builtin.end() ? row->second : known ? declared : std::string();
				if (action.empty()) {
					notes.push_back("emoji " + emoji + " (skill " + name + ") has no resolvable action — skipped");
					continue;
				}
				if (is_builtin_only(action)) {
					notes.push_back("emoji " + emoji + " maps to builtin-only action " + action + " — kept builtin");
					continue;
				}
				covered.insert(key);
				if (row == builtin.end()) added.push_back(emoji);
				Json entry{{"kind", "skill"}, {"emoji", emoji}, {"skill", name}};
				if (binding.at("args").is_string()) entry["args"] = binding.at("args");
				entry["mode"] = binding.at("mode");
				for (const char* field : {"model", "cwd"}) {
					if (binding.at(field).is_string()) entry[field] = binding.at(field);
				}
				entry["action"] = action;
				entries.push_back(std::move(entry));
			}
		}
	}
	Json uncovered = Json::array();
	for (const auto& action : actions()) {
		if (is_builtin_only(action.name)) continue;
		for (const auto emoji : action.emoji) {
			if (!is_reserved_for_seed(emoji) && !covered.contains(normalize_emoji(emoji))) uncovered.push_back(emoji);
		}
	}
	return Json{{"entries", std::move(entries)}, {"uncovered", std::move(uncovered)}, {"added", std::move(added)}, {"notes", std::move(notes)}};
}

std::string EntryFile::path() const {
	const auto name = (path_of(root_()) / ".claude" / "custom-reaction-workflows.json").u8string();
	return {name.begin(), name.end()};
}

Json EntryFile::read() const {
	std::ifstream in(path_of(path()), std::ios::binary);
	std::stringstream text;
	if (!in || !(text << in.rdbuf())) return Json::array();
	const auto parsed = lapilli::json::try_parse(text.str());
	return parsed ? normalize_entries(*parsed) : Json::array();
}

Json EntryFile::update(const std::function<Json(const Json&)>& change) {
	const std::lock_guard lock(mutex_);
	auto result = normalize_entries(change(read()));
	const auto target = path_of(path());
	fs::create_directories(target.parent_path());
	//途中で止まっても今のファイルを壊さないよう、別の名前に書いてから置き換える
	auto temporary = target;
	temporary += "." + shared::random_uuid() + ".tmp";
	try {
		std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
		out << lapilli::json::stringify(result, 2) << "\n";
		out.close();
		if (!out) throw std::runtime_error("custom reaction workflows could not be written");
		fs::rename(temporary, target);
	} catch (const std::exception&) {
		std::error_code ignored;
		fs::remove(temporary, ignored);
		throw;
	}
	return result;
}

} // namespace concordia::reactions
