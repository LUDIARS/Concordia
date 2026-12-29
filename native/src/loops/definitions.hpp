// Domain: workflow-loops
// まわる物 8 つと、通り抜ける物 8 つの段の表 (spec/feature/workflow-loops.md 第 2 章)。
// 段の名前は元の台帳の状態の名前のまま持つ。元の台帳に状態が増えたら、ここへ足す。
// Thread-safety: 作った後は変わらない表を返す。
#pragma once
#include "loops/model.hpp"

namespace concordia::loops {

namespace id {
inline constexpr std::string_view kGen5 = "gen5";
inline constexpr std::string_view kAutoLoop = "auto-loop";
inline constexpr std::string_view kReview = "revisor-pr";
inline constexpr std::string_view kSprint = "sprint";
inline constexpr std::string_view kDailyGoal = "daily-goal";
inline constexpr std::string_view kCronJob = "cron-job";
inline constexpr std::string_view kTriage = "actio-triage";
inline constexpr std::string_view kAna = "ana-flow";
inline constexpr std::string_view kTask = "federation-task";
inline constexpr std::string_view kIssue = "github-issue";
inline constexpr std::string_view kBounty = "bug-bounty";
inline constexpr std::string_view kDesk = "desk-request";
inline constexpr std::string_view kProposal = "launch-proposal";
inline constexpr std::string_view kKnowledge = "knowledge-flow";
inline constexpr std::string_view kConfirm = "confirm-run";
inline constexpr std::string_view kDirector = "director-case";
}

const std::vector<Workflow>& workflows();
const Workflow* find_workflow(std::string_view id);

} // namespace concordia::loops
