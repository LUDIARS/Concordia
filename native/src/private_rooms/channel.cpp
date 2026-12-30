// Domain: consultation
#include "private_rooms/channel.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::private_rooms {

namespace {

namespace permission = teams::permission;

constexpr const char* kLegacyPrivateCategory = "プライベート相談";
//Bot も同じ集合。自分の持たない権限を許そうとすると作成そのものが断られる
constexpr std::uint64_t kAllowed =
	permission::view_channel | permission::read_message_history | permission::send_messages | permission::attach_files | permission::embed_links;
constexpr std::uint64_t kStopped = permission::send_messages | permission::attach_files | permission::send_messages_in_threads |
	permission::create_public_threads | permission::create_private_threads;

teams::Overwrite merged(const teams::Channel& channel, const std::string& user_id, std::uint64_t allow, std::uint64_t deny) {
	const auto it = std::find_if(channel.overwrites.begin(), channel.overwrites.end(), [&](const teams::Overwrite& o) { return o.id == user_id; });
	teams::Overwrite out = it == channel.overwrites.end() ? teams::Overwrite{user_id, true, 0, 0} : *it;
	out.allow = (out.allow & ~deny) | allow;
	out.deny = (out.deny & ~allow) | deny;
	return out;
}

void align_name(const teams::Guild& guild, const teams::Channel& category) {
	if (category.name == kPrivateCategory) return;
	try {
		guild.rename_channel(category.id, kPrivateCategory);
	} catch (const teams::DiscordError&) {
		//名前は表示だけなので、次の作成で揃え直す
	}
}

} // namespace

std::vector<teams::Overwrite> closed_overwrites(const std::string& guild_id, const std::string& bot_id, const std::vector<std::string>& viewers) {
	std::vector<teams::Overwrite> out = {{guild_id, false, 0, permission::view_channel}};
	for (const auto& id : viewers) {
		const bool listed = std::any_of(out.begin(), out.end(), [&](const teams::Overwrite& o) { return o.member && o.id == id; });
		if (id != bot_id && !listed) out.push_back({id, true, kAllowed, 0});
	}
	out.push_back({bot_id, true, kAllowed, 0});
	return out;
}

std::string ensure_category(const teams::Guild& guild, const std::string& bot_id, const CategoryMemory& memory, const std::string& name) {
	const bool renames = name == kPrivateCategory;
	const auto channels = guild.channels();
	const auto stored = memory.get();
	const auto pick = [&](const auto& wanted) {
		const auto it = std::find_if(channels.begin(), channels.end(), [&](const teams::Channel& c) { return c.is(teams::ChannelType::category) && wanted(c); });
		return it == channels.end() ? nullptr : &*it;
	};
	const auto* found = stored ? pick([&](const teams::Channel& c) { return c.id == *stored && (renames || c.name == name); }) : nullptr;
	if (!found) found = pick([&](const teams::Channel& c) { return c.name == name || (renames && c.name == kLegacyPrivateCategory); });
	if (found && renames) align_name(guild, *found);
	const auto id = found ? found->id : guild.create_channel({name, teams::ChannelType::category, std::nullopt, closed_overwrites(guild.id(), bot_id, {})}).id;
	memory.set(id);
	return id;
}

teams::Channel create_closed(const teams::Guild& guild, const std::string& bot_id, const std::string& category_id, const std::string& name,
	const std::vector<std::string>& viewers, const std::string& reason) {
	return guild.create_channel({name, teams::ChannelType::text, category_id, closed_overwrites(guild.id(), bot_id, viewers)}, reason);
}

void grant_viewer(const teams::Guild& guild, const teams::Channel& channel, const std::string& user_id, const std::string& reason) {
	guild.set_overwrite(channel.id, merged(channel, user_id, kAllowed, 0), reason);
}

void lock_channel(const teams::Guild& guild, const teams::Channel& channel, const std::string& bot_id, const std::function<void(const std::string&)>& log) {
	std::size_t failed = 0;
	for (const auto& overwrite : channel.overwrites) {
		if (!overwrite.member || overwrite.id == bot_id) continue;
		try {
			guild.set_overwrite(channel.id, merged(channel, overwrite.id, 0, kStopped), "private channel closed");
		} catch (const teams::DiscordError& error) {
			++failed;
			if (log) log("private channel lock failed channel=" + channel.id + " member=" + overwrite.id + ": " + error.what());
		}
	}
	if (failed > 0) throw std::runtime_error("private channel lock failed for " + std::to_string(failed) + " member(s)");
}

} // namespace concordia::private_rooms
