// Domain: chat-platforms
// チームの Discord のコマンド (/team-role・/team-goal) と管理の操作面のボタン (TS 版 src/discord/commands/team-*.ts・
// team-admin-panel.ts。計画の決定 61、P9)。C++ 版がつなぐ Gateway は本社の Bot だけなので、本社のチームだけを扱う
// Thread-safety: 作った物は thread-safe
#pragma once
#include "notify/discord_interactions.hpp"
#include "notify/test_forum_interaction.hpp"
#include "teams/runtime.hpp"

#include <functional>
#include <string>

namespace concordia::teams {

using Post = std::function<bool(std::function<void()> job)>;
notify::SlashCommand team_role_command(TeamDiscord& teams, Post post);
notify::SlashCommand team_goal_command(TeamDiscord& teams, Post post);

struct PanelButtonDeps {
	TeamDiscord* teams = nullptr;
	std::string guild_id;
	std::function<bool(const std::string& user_id)> allowed;	//セッションを終わらせられる役職か
	notify::ComponentResponder responder;
};
//管理の操作面のボタンなら答えて true
bool handle_panel_component(const notify::ComponentInteraction& interaction, const PanelButtonDeps& deps);

} // namespace concordia::teams
