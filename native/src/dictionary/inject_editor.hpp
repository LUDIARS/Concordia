// Domain: org-dictionary
// 差し込みの文の一覧・編集・履歴・戻し (TS 版 src/control/major-inject-editor.ts と src/db/{major-inject,inject-manuals}-repo.ts。計画の決定 71)。
// 対象は 4 種類: builder (既定の文と上書き major_inject_overrides)・manual (表 inject_manuals)・template (表 delegation_templates の本文)・
//   file (rule/ と skills/ の 4 つ)。file は C++ 版ではリポジトリのファイルを読み書きせず、履歴 major_inject_history の最新の版を今の文とする。
// どの保存も版を 1 つ積む。消す口は無く、戻すのも新しい版になる。読むときも、履歴に無い今の文 (TS 版や手引きの口の編集) を版として残す。
// Thread-safety: org::Store が守る (InjectEditor は状態を持たない)
#pragma once
#include "dictionary/builtin.hpp"
#include "org/store.hpp"

#include <concepts>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

inline constexpr std::size_t kInjectMaxBytes = 32 * 1024;

//表 inject_manuals・major_inject_*・delegation_templates・delegation_template_prompt_edits。TS 版の移行の後と同じ形
void ensure_inject_schema(lapilli::sqlite::Database& db);

class InjectError : public std::runtime_error {
public:
	InjectError(const std::string& code, int status, Json detail = nullptr) : std::runtime_error(code), status(status), detail(std::move(detail)) {}
	int status;	//400・404・409
	Json detail;	//400 は細かい理由、409 は今の文。無ければ null
};

//[[CC:名前]] の使い方の誤り。{unknown, missing}
struct PlaceholderErrors {
	std::vector<std::string> unknown;
	std::vector<std::string> missing;
};
PlaceholderErrors check_builder_placeholders(const InjectDefinition& definition, std::string_view content);
//${名前} と ${名前:既定} のうち known に無い物
std::vector<std::string> unknown_template_variables(const std::vector<std::string>& known, std::string_view content);
//input_schema (JSON の文字列) の項目の名前。読めなければ空
std::vector<std::string> input_names(const std::string& input_schema);

class InjectEditor {
public:
	//write_enabled でなければ、読むときに履歴を足さない
	InjectEditor(org::Store& store, org::Clock clock, bool write_enabled) : store_(store), clock_(std::move(clock)), write_enabled_(write_enabled) {}

	std::vector<Json> list();
	Json get(const std::string& id);
	Json history(const std::string& id, std::optional<std::int64_t> before, std::int64_t limit);
	Json history_version(const std::string& id, std::int64_t version_id);

	struct Expected {
		std::string revision;	//今の文の SHA-256 (hex)
		std::optional<std::int64_t> version_id;
	};
	Json put(const std::string& id, const std::string& content, const Expected& expected, const char* change_kind = "edit");
	Json restore_default(const std::string& id, const Expected& expected);
	Json restore_version(const std::string& id, std::int64_t version_id, const Expected& expected);
	//TS 版が途中で落ちて残った「書けたか分からない」印を、今の文のまま片付ける
	Json resolve_file_outcome(const std::string& id, const std::string& operation_id, const Expected& expected);

	//手引き。行の無い kind は既定の文で埋めて返す (updated_at は 0)
	std::vector<Json> manuals();
	Json put_manual(const std::string& kind, const std::string& content);

private:
	template <std::invocable<org::Tx&> F>
	Json change(F&& run);
	org::Store& store_;
	org::Clock clock_;
	bool write_enabled_;
};

//辞書の配布 (sharing) が読む今の文。builder・manual・file だけ。{content, edited}
struct CurrentInject {
	std::string content;
	bool edited = false;	//既定の文と違う
};
CurrentInject current_inject(org::Tx& tx, const InjectDefinition& definition);
//テンプレートの本文の変化を履歴に残す (辞書の口からの編集)。変わっていなければ何もしない
void record_template_prompt(org::Tx& tx, const std::string& template_id, const std::string& before, const std::string& after, std::int64_t now_ms);

} // namespace concordia::dictionary
