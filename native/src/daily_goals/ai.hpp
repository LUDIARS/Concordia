// Domain: daily-goal-run
// デイリーゴールの AI の 2 か所: 投稿の読み取りと、進み具合の判定 (TS 版 src/daily-goal-run/{goal-extraction,progress-judge}.ts。計画の決定 71)。
//   - 「考える仕事」として 1 回だけ頼む。答えがまだなら nullopt、使えないときは理由を付けた失敗を返す
//   - 委託していて、受ける環境がまだ無いだけなら、失敗にせず待つ (nullopt)
//   - 判定の材料は目標・証跡・時間だけ。証跡など人の書いた文は「資料」として区切り、指示として読ませない (CC-DG-INV-06)
//   - 答えの中身の検査は reading (引用) と judgment (証跡のキー) が行う
// Thread-safety: 頼む口 (thinking::Desk) と同じ。待たない
#pragma once
#include "daily_goals/domain.hpp"
#include "thinking/desk.hpp"

namespace concordia::daily_goals {

//考える仕事の名前 (thinking::Work::feature)
inline constexpr const char* kReadingFeature = "daily_goal_reading";
inline constexpr const char* kJudgeFeature = "daily_goal_judge";

struct ExtractionResult {
	std::optional<Extracted> extracted;
	std::string error;	//extracted が無いとき、人に見せる理由
};
std::string extraction_prompt(const std::string& text);
//{project, goalText, acceptance, permissions, actioTaskIds, quotes}。形が違えば nullopt
std::optional<Extracted> parse_extraction(const Json& answer);
//key は下書きと本文から決まる名前
std::optional<ExtractionResult> extract_goal(thinking::Desk& desk, const std::string& key, const std::string& text);

struct JudgeInput {
	std::string goal_text;
	std::vector<std::string> acceptance;
	Evidence evidence;
	double elapsed_minutes = 0;	//登録から
	double remaining_minutes = 0;	//締切まで
};
struct JudgeResult {
	std::optional<Json> raw;	//normalize_judgment に渡す
	std::string error;
};
std::string judge_prompt(const JudgeInput& input);
//key はゴールと確認の時刻から決まる名前
std::optional<JudgeResult> judge_progress(thinking::Desk& desk, const std::string& key, const JudgeInput& input);

} // namespace concordia::daily_goals
