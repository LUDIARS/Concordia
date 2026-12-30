// Domain: chat-platforms
#include "teams/layout.hpp"

#include "org/registry.hpp"
#include "teams/roles.hpp"
#include "teams/surfaces.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::teams {

namespace {

constexpr const char* kAccessReason = "Concordia team management surface access sync";
constexpr std::uint64_t kViewerAllow = permission::view_channel | permission::read_message_history;
constexpr std::uint64_t kBotAllow = kViewerAllow | permission::send_messages | permission::embed_links;

const Channel* find_channel(const std::vector<Channel>& channels, const std::string& id) {
	const auto it = std::find_if(channels.begin(), channels.end(), [&](const Channel& c) { return c.id == id; });
	return it == channels.end() ? nullptr : &*it;
}

const Channel* find_named(const std::vector<Channel>& channels, const std::string& category_id, ChannelType type, const std::string& name) {
	const auto it = std::find_if(channels.begin(), channels.end(),
		[&](const Channel& c) { return c.parent_id == category_id && c.is(type) && channel_name_key(c.name) == channel_name_key(name); });
	return it == channels.end() ? nullptr : &*it;
}

//そのサーバーにいる人だけ
ManagementViewers viewers_in(const Guild& guild, const ManagementViewers& viewers) {
	ManagementViewers out;
	for (const auto& id : viewers) {
		try {
			(void)guild.member(id);
			out.push_back(id);
		} catch (const DiscordError& error) {
			if (!error.unknown_member()) throw;
		}
	}
	return out;
}

std::string ensure_category(org::Store& store, const org::Clock& clock, const Guild& guild, const Json& team, const std::vector<Channel>& channels) {
	const auto name = team.at("name").get<std::string>();
	const auto stored = org::text_of(team, "discord_category_id");
	const auto* existing = stored ? find_channel(channels, *stored) : nullptr;
	if (existing && existing->is(ChannelType::category)) {
		if (existing->name != name) guild.rename_channel(existing->id, name);
		return existing->id;
	}
	const auto id = guild.create_channel({name, ChannelType::category, std::nullopt, {}}).id;
	store.write([&](org::Tx& tx) {
		return tx.exec("UPDATE teams SET discord_category_id = ?, updated_at = ? WHERE id = ?", {id, clock.now_ms(), team.at("id")});
	});
	return id;
}

Channel ensure_surface(org::Store& store, const Guild& guild, const std::string& team_id, const std::string& category_id, std::string_view surface,
	const std::vector<Channel>& channels, const std::vector<Overwrite>& overwrites) {
	const auto type = surface == kForumSurface ? ChannelType::forum : ChannelType::text;
	const auto stored = surface_channel(store, team_id, surface);
	if (const auto* existing = stored ? find_channel(channels, *stored) : nullptr; existing && existing->parent_id == category_id && existing->is(type)) return *existing;
	const auto name = surface_channel_name(surface);
	const auto* same = find_named(channels, category_id, type, name);
	auto out = same ? *same : guild.create_channel({name, type, category_id, overwrites});
	save_surface(store, team_id, surface, out.id);
	return out;
}

void sync_access(const Guild& guild, const Channel& channel, const std::string& bot_id, const ManagementViewers& viewers) {
	const auto plan = plan_management_access(guild.id(), bot_id, viewers, channel.overwrites);
	for (const auto& overwrite : plan.set) guild.set_overwrite(channel.id, overwrite, kAccessReason);
	for (const auto& id : plan.remove) guild.delete_overwrite(channel.id, id, kAccessReason);
}

void ensure_roles(const Guild& guild, const std::vector<std::string>& names) {
	if (names.empty()) return;
	const auto roles = guild.info().roles;
	for (const auto& name : names) {
		if (std::none_of(roles.begin(), roles.end(), [&](const Role& r) { return r.name == name; })) {
			guild.create_role(name, "Cc team role setup");
		} else if (!choose_role(name, {name}, roles).error.empty()) {
			throw std::runtime_error("team role name conflicts with existing role");
		}
	}
}

void ensure_extra_channels(const Guild& guild, const std::string& category_id, const std::vector<std::string>& names, const std::vector<Channel>& channels) {
	for (const auto& name : names) {
		if (!find_named(channels, category_id, ChannelType::text, name)) guild.create_channel({name, ChannelType::text, category_id, {}});
	}
}

} // namespace

AccessPlan plan_management_access(const std::string& guild_id, const std::string& bot_id, const ManagementViewers& viewers, const std::vector<Overwrite>& current) {
	AccessPlan plan;
	const auto want = [&](const std::string& id, bool member, std::uint64_t allow, std::uint64_t deny) {
		const auto it = std::find_if(current.begin(), current.end(), [&](const Overwrite& o) { return o.id == id; });
		Overwrite next = it == current.end() ? Overwrite{id, member, 0, 0} : *it;
		next.allow = (next.allow | allow) & ~deny;
		next.deny = (next.deny | deny) & ~allow;
		if (it == current.end() || !(next == *it)) plan.set.push_back(next);
	};
	want(guild_id, false, 0, permission::view_channel);
	//役職への許可が残っていると、名簿に無い人が見える
	for (const auto& o : current) {
		if (!o.member && o.id != guild_id) want(o.id, false, 0, permission::view_channel);
	}
	for (const auto& id : viewers) {
		if (id != bot_id) want(id, true, kViewerAllow, 0);
	}
	want(bot_id, true, kBotAllow, 0);
	for (const auto& o : current) {
		if (o.member && o.id != bot_id && std::find(viewers.begin(), viewers.end(), o.id) == viewers.end()) plan.remove.push_back(o.id);
	}
	return plan;
}

void ensure_team_layout(org::Store& store, const org::Clock& clock, const Guild& guild, const std::string& team_id, const ManagementViewers& roster) {
	const auto team = org::find_team(store, team_id, false);
	if (!team) throw std::runtime_error("team not found: " + team_id);
	const auto channels = guild.channels();
	const auto category_id = ensure_category(store, clock, guild, *team, channels);
	const auto bot_id = guild.bot_user_id();
	const auto viewers = viewers_in(guild, roster);
	for (const auto surface : kSurfaces) {
		const bool restricted = surface == kManagementSurface;
		//作ってから閉じると、その間は誰でも見られるので、作るときに閉じる
		const auto closed = restricted ? plan_management_access(guild.id(), bot_id, viewers, {}).set : std::vector<Overwrite>{};
		const auto channel = ensure_surface(store, guild, team_id, category_id, surface, channels, closed);
		if (restricted) sync_access(guild, channel, bot_id, viewers);
	}
	const auto settings = lapilli::json::parse(team->at("settings_json").get<std::string>());
	ensure_roles(guild, role_settings(*team).role_names);
	ensure_extra_channels(guild, category_id, settings.value("extra_channels", std::vector<std::string>{}), channels);
}

} // namespace concordia::teams
