// Domain: daily-goal-run
// デイリーゴールの AI の 2 か所: 投稿の読み取りと、進み具合の判定 (TS 版 src/daily-goal-run/{goal-extraction,progress-judge}.ts。計画の決定 71)。
//   - 組織の API キーと予算を通る ai::Caller だけを使い、同じ依頼を送り直さない。使えないときは理由を付けた失敗を返す
//   - 判定の材料は目標・証跡・時間だけ。証跡など人の書いた文は「資料」として区切り、指示として読ませない (CC-DG-INV-06)
//   - 答えの中身の検査は reading (引用) と judgment (証跡のキー) が行う
// Thread-safety: Caller と同じ。応答まで待つので、受付の糸からは呼ばない
#pragma once
#include "ai/caller.hpp"
#include "daily_goals/domain.hpp"

namespace concordia::daily_goals {

struct ExtractionResult {
	std::optional<Extracted> extracted;
	std::string error;	//extracted が無いとき、人に見せる理由
};
std::string extraction_prompt(const std::string& text);
//{project, goalText, acceptance, permissions, actioTaskIds, quotes}。形が違えば nullopt
std::optional<Extracted> parse_extraction(const Json& answer);
ExtractionResult extract_goal(ai::Caller& caller, const std::string& text);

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
JudgeResult judge_progress(ai::Caller& caller, const JudgeInput& input);

} // namespace concordia::daily_goals
