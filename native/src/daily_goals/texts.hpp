// Domain: daily-goal-run
// デイリーゴールの文面 (TS 版 src/daily-goal-run/{post-replies,card,day-summary}.ts と src/discord/daily-goal-card-render.ts)。
// Discord の投稿の本文は 1900 字に収め、末尾の印で投稿を見分ける。メンションが動くのは不調の知らせの投稿者 1 人だけ。
// Thread-safety: 純関数だけ
#pragma once
#include "daily_goals/reading.hpp"

namespace concordia::daily_goals {

//---- 投稿への返事
std::string channel_topic();
struct DraftReplyInput {
	std::optional<Extracted> extracted;
	std::optional<std::string> project;	//登録簿で決まった名前
	std::vector<std::string> missing;
	std::optional<std::string> failure;	//AI の読み取りに失敗した理由
};
//委託した読み取りを待っているとき。notice は待っている理由
std::string reading_wait_reply(const std::string& notice);
std::string draft_reply(const DraftReplyInput& input);
std::string registered_reply(const Goal& goal, const std::vector<Permission>& dropped, const std::string& deadline, bool near_deadline);
std::string no_goal_reply(const std::string& date);

//---- カードと知らせ (Discord の message)
struct GoalCardInput {
	Goal goal;
	std::vector<Checkpoint> checkpoints;
	std::vector<TimelineEntry> timeline;
	std::int64_t now = 0;
	std::string boundary;
};
Json goal_card(const std::string& card_id, const GoalCardInput& input);
Json reminder_card(const std::string& card_id, const std::string& date);
Json day_summary_card(const std::string& card_id, const Day& day, const std::vector<Goal>& goals);
std::string card_marker(const std::string& card_id);
inline constexpr std::string_view kStopPrefix = "dg:stop:";
inline constexpr std::string_view kResendPrefix = "dg:resend:";

//不調の知らせの文 (メンション抜き) と、投稿者 1 人をメンションする message
std::string alert_text(const Goal& goal, const Judgment& judgment, std::string_view kind);
Json alert_message(const std::string& user_id, const std::string& text);

//---- 日のまとめ
struct SummaryGoal {
	Goal goal;
	std::vector<EvidenceItem> evidence;
	std::optional<Judgment> last_judgment;
};
struct Summary {
	std::string title;
	std::string markdown;
};
//ゴールも下書きも無い日・目標なしの日は nullopt (記載しない)
std::optional<Summary> day_summary(const std::string& date, const std::vector<SummaryGoal>& goals, const std::vector<Draft>& drafts, bool no_goal);

} // namespace concordia::daily_goals
