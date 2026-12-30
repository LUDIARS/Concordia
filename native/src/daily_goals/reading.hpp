// Domain: daily-goal-run
// 投稿の読み取りの判断 (TS 版 src/daily-goal-run/{no-goal-policy,structured-post-parser,extraction-guard,draft-policy,confirmation-policy}.ts)。
//   - 書式どおりの投稿は AI を通さずに読む。AI が読んだ物は、本文に実在する引用のある項目だけを採る (CC-DG-INV-04・09)
//   - 許可は本文に書かれ、投稿した人の役職で認められる物だけ
// Thread-safety: 純関数だけ
#pragma once
#include "daily_goals/domain.hpp"

namespace concordia::daily_goals {

//前後の空白・句読点・「です」などを除いて「目標なし」だけの投稿か
bool is_no_goal_post(std::string_view text);

//「プロジェクト:」「ゴール:」「受入条件:」のどれかの行があるか
bool is_structured_post(std::string_view text);
Permissions parse_permission_words(std::string_view value);
Extracted parse_structured_post(std::string_view text);

struct Guarded {
	Extracted extracted;
	std::vector<std::string> dropped;	//根拠が無くて捨てた項目
};
Guarded guard_extraction(std::string_view text, const Extracted& raw);

struct ProjectTarget {
	std::string project;
	std::string repo_path;
};
struct CompleteGoal {
	std::string project;
	std::string repo_path;
	std::string goal_text;
	std::vector<std::string> acceptance;
	std::vector<std::string> task_ids;
	Permissions permissions{};
};
struct DraftDecision {
	std::optional<CompleteGoal> goal;	//そろっているとき
	std::vector<std::string> missing;
	bool project_unresolved = false;	//名前は書いてあるが 1 つに決まらない
};
//extracted は guard_extraction を通した物。resolved は登録簿で 1 つに決まったプロジェクト
DraftDecision evaluate_draft(const std::optional<Extracted>& extracted, const std::optional<ProjectTarget>& resolved);

//登録できない理由。できるなら nullopt
std::optional<std::string> refuse_confirmer(const Actor& actor, const Permissions& permissions);
struct Capped {
	Permissions permissions{};
	std::vector<Permission> dropped;
};
//マージと反映は管理職以上だけ
Capped cap_permissions(const Actor& actor, const Permissions& permissions);

} // namespace concordia::daily_goals
