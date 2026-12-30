// Domain: chat-platforms
// チーム管理のチャンネルの操作面 (一覧と一時停止・再開のボタン。TS 版 src/discord/team-admin-panel.ts。計画の決定 61、P9)。
// 1 通の投稿を書き換えて保つ。投稿の ID は discord_config の team_admin_panel_message_id
// Thread-safety: 関数だけ
#pragma once
#include "notify/discord_config.hpp"
#include "teams/guild.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::teams {

struct PanelControl {
	bool suspend = false;
	std::string team_id;
};
//customId が "teamadm:<suspend|resume>:team_<32 桁の 16 進>" なら読む
std::optional<PanelControl> parse_panel_control(const std::string& custom_id);

//teams の行 (名前の順) から投稿を作る
Json render_team_panel(const std::vector<Json>& teams);

//覚えている投稿を書き換える。消えていれば新しく投稿して覚え直す
void refresh_team_panel(const Guild& guild, notify::DiscordConfigRepository& config, const std::string& channel_id, const std::vector<Json>& teams);

} // namespace concordia::teams
