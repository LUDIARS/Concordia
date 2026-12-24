// Domain: chat-platforms
// @spec Reaction Workflow — リアクション駆動の処理ディスパッチ / 1. 絵文字 → スキル 写像 / 1-a. 解決順と保存先
// 絵文字への割り当ての表 `<workspaceRoot>/.claude/custom-reaction-workflows.json`
// (TS 版 src/platform/reaction-workflow-{store,skill,presets}.ts の写し。計画の決定 71)。
//   スキルの割り当て   {kind: "skill", emoji, skill, mode, args?, model?, cwd?, action?, label?}
//   自由な指示の割り当て {emoji, label, prompt, model?, cwd?}
// ファイルは TS 版・手での編集と共有するので、読むたびに検査し、読めない物は捨てる。
// Thread-safety: 純関数と、mutex で読み書きを直列にした EntryFile
#pragma once
#include "reactions/vocabulary.hpp"

#include <functional>
#include <mutex>

namespace concordia::reactions {

bool is_skill_entry(const Json& entry);
Json normalize_entries(const Json& parsed);	//配列。受けられない要素は捨てる

//絵文字・操作から引く。無ければ nullptr
const Json* match_skill(const Json& entries, std::string_view emoji);
const Json* match_prompt(const Json& entries, std::string_view emoji);
const Json* find_skill_for_action(const Json& entries, std::string_view action);
//機械的な操作 (スキルに割り当てない)
bool is_builtin_only(std::string_view action);

//同じ絵文字のスキルの割り当てを入れ替える。自由な指示は残す
Json merge_skills(const Json& existing, const Json& incoming);
Json without_skill(const Json& existing, std::string_view emoji);

//はじめの例。available はスキルがカタログにあるか
const Json& presets();
Json add_missing_presets(const Json& existing, const std::function<bool(const std::string& skill)>& available);

//スキルの側の宣言 (カタログの rwf) から割り当てを作る: {entries, uncovered, added, notes}
Json build_seed(const Json& catalog_skills);

class EntryFile {
public:
	explicit EntryFile(std::function<std::string()> workspace_root) : root_(std::move(workspace_root)) {}
	[[nodiscard]] std::string path() const;
	[[nodiscard]] Json read() const;	//無い・読めないなら空
	//読んで直して書く。書けなければ例外 (今のファイルは残る)
	Json update(const std::function<Json(const Json& existing)>& change);

private:
	std::function<std::string()> root_;
	mutable std::mutex mutex_;
};

} // namespace concordia::reactions
