// Domain: org-dictionary
// 組織の辞書が初めから持つ文 (計画の決定 71)。文そのものは builtin_texts.hpp (TS 版から書き出した物) に入っている。
//   definitions 差し込みの文 (TS 版 src/control/major-inject-catalog.ts)。files 参照ファイル (rule/・skills/ の 4 つ。C++ 版はリポジトリのファイルを読まない)
//   manuals kind 別の手引き (TS 版 src/control/inject-manual-seed.ts)。formats ユースケースの雛形 (TS 版 src/dialogue/formats.ts)
// Thread-safety: 初めて呼んだときに 1 度だけ読み、後は変わらない
#pragma once
#include <lapilli/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

struct InjectDefinition {
	std::string id;
	std::string label;
	std::string workflow;
	std::string case_id;
	std::string target_kind;	//builder・manual・file (個別テンプレートは表の行なのでここには無い)
	std::string origin;	//builtin_override・inject_manuals・repo_file
	std::string apply_scope;
	std::string scope_kind;	//builder だけ
	std::string apply_when;	//空なら無し
	std::string source_path;	//file だけ
	std::string manual_kind;	//manual だけ (表 inject_manuals の kind)
	std::vector<std::string> placeholders;
	std::vector<std::string> required_placeholders;
	std::string content;	//既定の文
};

//builder・file・manual の順 (TS 版の一覧と同じ)
const std::vector<InjectDefinition>& inject_definitions();
const InjectDefinition* find_inject_definition(std::string_view id);
//kind の決まった順 (設計相談・実装・レビュー・テスト・雑用)
const std::vector<std::string>& manual_kinds();
const InjectDefinition* find_manual(std::string_view kind);

//{key, name, workMode, useRequesterProfile, intake, summary, preData} の並び
const Json& use_case_formats();
//無ければ nullptr
const Json* find_use_case_format(std::string_view key);

} // namespace concordia::dictionary
