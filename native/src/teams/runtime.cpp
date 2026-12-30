// Domain: chat-platforms
#include "teams/runtime.hpp"

#include "org/registry.hpp"
#include "teams/panel.hpp"

namespace concordia::teams {

namespace {

constexpr std::size_t kQueueLimit = 256;
constexpr const char* kPanelChannelKey = "team_admin_channel_id";

} // namespace

TeamDiscord::TeamDiscord(RuntimeDeps deps)
	: deps_(std::move(deps)), assigner_({deps_.store, deps_.clock, deps_.guild_for, [this](const RoleChangeNotice& notice) {
		  queue("team role notice audit=" + notice.audit_id, [this, notice] {
			  with_team(notice.team_id, [&](const Json&, const Guild& guild) { post_audit_card(*deps_.store, deps_.clock, guild, role_card(notice), deps_.log); });
		  });
	  }}), lane_(1, kQueueLimit) {}

void TeamDiscord::queue(const std::string& what, std::function<void()> work) {
	const auto posted = lane_.post([this, what, work = std::move(work)] {
		try {
			work();
		} catch (const std::exception& error) {
			deps_.log(what + " failed: " + error.what());
		}
	});
	if (!posted) deps_.log(what + " dropped (busy)");
}

void TeamDiscord::with_team(const std::string& team_id, const std::function<void(const Json&, const Guild&)>& work) {
	const auto team = org::find_team(*deps_.store, team_id, false);
	if (!team) return;
	if (const auto guild = deps_.guild_for(org::text_of(*team, "subsidiary_id"))) work(*team, *guild);
}

void TeamDiscord::ensure_layout(const std::string& team_id) {
	with_team(team_id, [&](const Json&, const Guild& guild) { ensure_team_layout(*deps_.store, deps_.clock, guild, team_id, deps_.viewers()); });
}

void TeamDiscord::ensure_all() {
	for (const auto& row : deps_.store->read([](org::Tx& tx) { return tx.query("SELECT id FROM teams ORDER BY name"); })) {
		const auto id = row.at("id").get<std::string>();
		queue("team layout team=" + id, [this, id] { ensure_layout(id); });
	}
}

void TeamDiscord::refresh_panel() {
	const auto channel_id = deps_.config->get(kPanelChannelKey);
	const auto guild = deps_.guild_for(std::nullopt);
	if (channel_id && !channel_id->empty() && guild) refresh_team_panel(*guild, *deps_.config, *channel_id, org::list_teams(*deps_.store, std::nullopt));
}

void TeamDiscord::start() {
	queue("team-admin panel", [this] { refresh_panel(); });
	ensure_all();
}

void TeamDiscord::stop() { lane_.stop(); }

void TeamDiscord::team_created(const Json& team) {
	const auto id = team.at("id").get<std::string>();
	queue("team-admin panel", [this] { refresh_panel(); });
	queue("team layout team=" + id, [this, id] { ensure_layout(id); });
	queue("team-audit-card team=" + id, [this, id, card = created_card(deps_.clock.new_uuid(), team)] {
		with_team(id, [&](const Json&, const Guild& guild) { post_audit_card(*deps_.store, deps_.clock, guild, card, deps_.log); });
	});
}

void TeamDiscord::team_changed(const std::string& team_id, const std::vector<std::string>& fields) {
	queue("team-admin panel", [this] { refresh_panel(); });
	queue("team layout team=" + team_id, [this, team_id] { ensure_layout(team_id); });
	queue("team-audit-card team=" + team_id, [this, team_id, card = changed_card(deps_.clock.new_uuid(), team_id, fields)] {
		with_team(team_id, [&](const Json&, const Guild& guild) { post_audit_card(*deps_.store, deps_.clock, guild, card, deps_.log); });
	});
}

void TeamDiscord::staff_changed() { ensure_all(); }

void TeamDiscord::post_report(ReportCard card) {
	queue("team card team=" + card.team_id, [this, card = std::move(card)] {
		with_team(card.team_id, [&](const Json&, const Guild& guild) { post_report_card(*deps_.store, guild, card, deps_.log); });
	});
}

} // namespace concordia::teams
