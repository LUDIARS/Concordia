// Domain: chat-platforms
#include "teams/panel.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::teams {

namespace {

constexpr const char* kMessageKey = "team_admin_panel_message_id";
constexpr std::size_t kButtonsPerRow = 5;
constexpr std::size_t kMaxRows = 5;
constexpr std::size_t kMaxLabel = 80;
constexpr std::size_t kMaxDescription = 4000;
constexpr int kInfoColor = 0x5865f2;
constexpr int kSecondary = 2;
constexpr int kSuccess = 3;

std::string clip(const std::string& text, std::size_t max) {
	return lapilli::text::js_length(text) <= max ? text : lapilli::text::js_slice(text, 0, static_cast<long long>(max) - 1) + "…";
}

bool is_team_id(const std::string& id) {
	return id.size() == 37 && id.starts_with("team_") &&
		std::all_of(id.begin() + 5, id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

Json button(const Json& team) {
	const bool suspended = !team.at("suspended_at").is_null();
	return Json{{"type", 2}, {"custom_id", std::string("teamadm:") + (suspended ? "resume:" : "suspend:") + team.at("id").get<std::string>()},
		{"label", clip((suspended ? "▶ 再開: " : "⏸ 一時停止: ") + team.at("name").get<std::string>(), kMaxLabel)}, {"style", suspended ? kSuccess : kSecondary},
		{"disabled", false}};
}

} // namespace

std::optional<PanelControl> parse_panel_control(const std::string& custom_id) {
	const auto parts = lapilli::text::split(custom_id, ':');
	if (parts.size() != 3 || parts[0] != "teamadm" || (parts[1] != "suspend" && parts[1] != "resume") || !is_team_id(parts[2])) return std::nullopt;
	return PanelControl{parts[1] == "suspend", parts[2]};
}

Json render_team_panel(const std::vector<Json>& teams) {
	std::string lines;
	Json rows = Json::array();
	for (std::size_t i = 0; i < teams.size(); ++i) {
		const auto& team = teams[i];
		const auto label = "**" + team.at("name").get<std::string>() + "** (`" + team.at("slug").get<std::string>() + "`)";
		lines += (i == 0 ? "" : "\n") + (team.at("suspended_at").is_null() ? "🟢 " + label : "⏸ " + label + " — 一時停止中 (定時ジョブ対象外)");
		if (i % kButtonsPerRow == 0) rows.push_back(Json{{"type", 1}, {"components", Json::array()}});
		rows.back().at("components").push_back(button(team));
	}
	std::string footer = "一時停止中は朝礼・定例・issue scout・タスク整理の定時ジョブが止まります (手動 spawn は可)";
	if (rows.size() > kMaxRows) {
		footer += " / 操作行が上限 (5) を超えたため " + std::to_string(rows.size() - kMaxRows) + " 行を省略しています";
		rows.erase(rows.begin() + kMaxRows, rows.end());
	}
	const auto description = teams.empty() ? std::string("チームはまだ登録されていません。") : clip(lines, kMaxDescription);
	return Json{{"embeds", Json::array({Json{{"title", "チーム管理"}, {"color", kInfoColor}, {"description", description}, {"footer", Json{{"text", footer}}}}})},
		{"components", std::move(rows)}};
}

void refresh_team_panel(const Guild& guild, notify::DiscordConfigRepository& config, const std::string& channel_id, const std::vector<Json>& teams) {
	const auto channel = guild.channel(channel_id);
	if (!channel || !channel->is(ChannelType::text)) throw std::runtime_error("team-admin channel unavailable");
	const auto panel = render_team_panel(teams);
	if (const auto message_id = config.get(kMessageKey); message_id && notify::is_snowflake(*message_id)) {
		try {
			guild.edit(channel_id, *message_id, panel);
			return;
		} catch (const DiscordError& error) {
			//消えたと分かったときだけ作り直す (届かなかっただけなら次に書き換える)
			if (error.status != 404) throw;
		}
	}
	config.set(kMessageKey, guild.send(channel_id, panel).at("id").get<std::string>());
}

} // namespace concordia::teams
