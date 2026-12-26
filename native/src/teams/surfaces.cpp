// Domain: chat-platforms
#include "teams/surfaces.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::teams {

std::string surface_channel_name(std::string_view surface) {
	if (surface == kManagementSurface) return "管理";
	return std::string(surface) + (surface == kForumSurface ? "フォーラム" : "");
}

std::string channel_name_key(std::string_view name) {
	auto out = lapilli::text::ascii_lower(name);
	std::replace(out.begin(), out.end(), ' ', '-');
	return out;
}

const std::vector<CardKind>& card_kinds() {
	constexpr int kPlain = 0x99aab5;
	static const std::vector<CardKind> kKinds = {
		{"standup", kGoalSurface, 0x5865f2, "", false},
		{"meeting", kNoticeSurface, 0xeb459e, "", false},
		{"task-kanban", "タスクボード", 0x57f287, "", false},
		{"issue-hypothesis", "タスクボード", 0x9b59b6, "課題スカウト", false},
		{"review", kNoticeSurface, kPlain, "", false},
		{"delay", kManagementSurface, kPlain, "", true},
		{"adjust", kManagementSurface, kPlain, "", true},
	};
	return kKinds;
}

const CardKind* find_card_kind(std::string_view kind) {
	const auto& kinds = card_kinds();
	const auto it = std::find_if(kinds.begin(), kinds.end(), [&](const CardKind& k) { return k.kind == kind; });
	return it == kinds.end() ? nullptr : &*it;
}

std::optional<std::string> surface_channel(org::Store& store, const std::string& team_id, std::string_view surface) {
	const auto row = store.read([&](org::Tx& tx) {
		return tx.first("SELECT channel_id FROM team_surfaces WHERE team_id = ? AND surface = ?", {team_id, std::string(surface)});
	});
	return row ? org::text_of(*row, "channel_id") : std::nullopt;
}

void save_surface(org::Store& store, const std::string& team_id, std::string_view surface, const std::string& channel_id) {
	store.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO team_surfaces(team_id, surface, channel_id) VALUES (?, ?, ?) ON CONFLICT(team_id, surface) DO UPDATE SET channel_id = excluded.channel_id",
			{team_id, std::string(surface), channel_id});
	});
}

bool is_exclusive_surface(org::Store& store, const std::string& team_id, std::string_view surface, const std::string& channel_id) {
	const auto rows = store.read([&](org::Tx& tx) { return tx.query("SELECT team_id, surface FROM team_surfaces WHERE channel_id = ? LIMIT 2", {channel_id}); });
	return rows.size() == 1 && rows[0].at("team_id") == team_id && rows[0].at("surface") == std::string(surface);
}

} // namespace concordia::teams
