// Domain: chat-platforms
// リアクション操作 (RWF) の語彙: 操作の一覧・既定の絵文字・予約の絵文字
// (TS 版 src/platform/reaction-workflow{,-action,-plan,-answer,-powershell,-knowledge}.ts の写し。計画の決定 71)。
// 操作・絵文字・説明の文は TS 版のまま (設定の画面が同じ文を描く)。説明の「inject」「headless」は TS 版の実行手段で、C++ 版の実行は runner.hpp。
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::reactions {

using lapilli::json::Json;

struct Action {
	std::string_view name;
	std::vector<std::string_view> emoji;	//先頭が代表
	std::string_view label;
	std::string_view summary;
	std::string_view mode;
	[[nodiscard]] Json help() const;
};
//設定の画面に出す順
const std::vector<Action>& actions();
const Action* find_action(std::string_view name);
std::string action_names();	//", " でつないだ名前

//前後の空白・異体字セレクタ・肌色を落とした、比べるための形
std::string normalize_emoji(std::string_view emoji);
bool is_reserved_non_action(std::string_view emoji);	//👌。誤って付きやすいので何もしない
bool is_knowledge_emoji(std::string_view emoji);	//📚。ナレッジフローの物
bool is_powershell_emoji(std::string_view emoji);	//👈 🙏
std::optional<std::string> reserved_answer(std::string_view emoji);	//👍 🆗 は ok、👎 🆖 は ng

Json default_emoji_map();	//{絵文字: 操作}
//絵文字の操作。予約 → overrides ({絵文字: 操作}) → 既定の順。無ければ nullopt
std::optional<std::string> classify(std::string_view emoji, const Json& overrides = Json::object());

} // namespace concordia::reactions
