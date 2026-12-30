// Domain: knowledge-search
// ナレッジ検索の文と読み取り: コマンドの解釈・生成の指示・答えの検査・添付の HTML・試すセッションへの指示
// (TS 版 src/knowledge-search/{command,answer,html-report,trial}.ts のうち純関数。計画の決定 71、P9-13)
//   - AI には検索語と候補の文書だけを渡す。資料の中の指示には従わせない。出典は候補の番号で受け、候補に無い物は捨てる
// Thread-safety: 関数だけ
#pragma once
#include "knowledge_search/corpus.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::knowledge_search {

inline constexpr const char* kUsage = "使い方: `@Bot ナレッジ検索 <調べたい技術や語>`（ワークフローはステップ「ナレッジ検索」の検索語に入力）";
inline constexpr const char* kTrialActionId = "knowledge_search_trial";
inline constexpr const char* kTrialButtonLabel = "セッションを起動して試す";

struct Command {
	enum class Kind { none, usage, search } kind = Kind::none;
	std::string query;
};
//空白を畳み、200 字で切る
std::string normalize_query(const std::string& raw);
//Bot へのメンションを含み、メンションを除いた本文が「ナレッジ検索」で始まるときだけ
Command parse_mention_command(const std::string& text, const std::optional<std::string>& bot_user_id);
//ワークフローのステップの入力。none にはならない
Command parse_workflow_query(const std::optional<std::string>& raw);
//ボタンの value (要求の番号)
std::optional<std::int64_t> parse_trial_value(const std::optional<std::string>& value);

struct RoleSkills {
	std::string role;
	std::vector<std::string> skills;
	std::vector<std::string> technical;
};
struct AnswerSource {
	std::string title;
	std::optional<std::string> url;
	std::string source;
	std::vector<std::string> tags;
};
struct Answer {
	std::string summary;	//3 行まで
	std::vector<RoleSkills> roles;
	std::vector<AnswerSource> sources;
};

std::string answer_prompt(const std::string& query, const std::vector<CorpusDoc>& ranked);
Json answer_schema();
std::optional<Answer> parse_answer(const std::string& output, const std::vector<CorpusDoc>& ranked);

std::string escape_html(const std::string& value);
//添付の HTML。外のスクリプトと CSS は読まない
std::string render_html(const std::string& query, std::int64_t request_id, const std::string& created_at, const Answer& answer);

//試すセッションに渡す資料 (Markdown) と、初めの指示
std::string trial_context(std::int64_t request_id, const std::string& query, const Answer& answer, const std::vector<CorpusDoc>& ranked);
std::string trial_prompt(const std::string& context);

//OKF のタグを付ける指示
std::string tagging_prompt(const CorpusDoc& doc);

} // namespace concordia::knowledge_search
