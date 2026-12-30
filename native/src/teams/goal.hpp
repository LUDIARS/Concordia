// Domain: chat-platforms
// 登録したチームの役職へ目標を告知する (TS 版 src/team-goal-announcements・src/discord/team-goal-target.ts。計画の決定 61、P9)。
//   - 投稿できるのは、そのチームの「目標」の面で、チームに登録した役職を管理できる人だけ
//   - 依頼キーごとに先に予約してから送る。送れたか分からないときは送り直さず「確定できない」と答える
// Thread-safety: thread-safe (状態は org::Store と Discord にだけある)
#pragma once
#include "org/store.hpp"
#include "teams/guild.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::teams {

struct GoalRequest {
	std::optional<std::string> subsidiary_id;
	std::string team_id;
	std::string channel_id;
	std::string role_id;
	std::string actor_id;
	std::string request_key;
	std::string body;
};

//本文を投稿の形にする。空・長すぎる・メンションを含むなら nullopt
std::optional<Json> goal_message(const std::string& role_id, const std::string& body, const std::string& nonce);

struct GoalTeam {
	std::optional<std::string> subsidiary_id;
	std::optional<std::string> category_id;
	std::optional<std::string> goal_channel_id;
	bool exclusive = false;
	std::vector<std::string> role_names;
	std::vector<std::string> other_role_names;	//同じ会社のほかのチームの役職
};
//チームの登録と、投稿しようとしているチャンネル・役職が食い違わないか
bool goal_target_matches(const GoalTeam& team, const GoalRequest& request, const Channel& channel, const std::string& guild_id, const std::vector<Role>& roles);

//実行した人にだけ見せる答えの文。warn は確定できなかったとき・確かめられなかったときの記録
std::string announce_goal(org::Store& store, const Guild& guild, const GoalRequest& request, const std::function<void(const std::string&)>& warn);

} // namespace concordia::teams
