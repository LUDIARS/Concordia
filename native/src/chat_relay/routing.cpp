// Domain: discord-chat-relay
#include "chat_relay/routing.hpp"

#include <algorithm>

namespace concordia::chat_relay {

namespace {

using ChannelsOf = const std::vector<std::string>& (*)(const Target&);

const std::vector<std::string>& chat_channels(const Target& target) { return target.channel_ids; }
const std::vector<std::string>& notice_channels(const Target& target) { return target.notice_channel_ids; }

bool has(const std::vector<std::string>& ids, const std::string& id) {
	return std::find(ids.begin(), ids.end(), id) != ids.end();
}

Route route_by_channels(const std::vector<Target>& targets, const Place& place, const IsSessionChannel& is_session_channel,
	ChannelsOf channels_of) {
	Route route;
	const Target* owner = nullptr;
	for (const auto& target : targets) {
		if (!target.enabled) continue;
		const auto& channels = channels_of(target);
		if (has(channels, place.channel_id)) {
			owner = &target;
			route.channel_id = place.channel_id;
			break;
		}
		if (place.parent_id && has(channels, *place.parent_id)) {
			owner = &target;
			route.channel_id = *place.parent_id;
			route.thread_id = place.channel_id;
			break;
		}
	}
	if (!owner) return Route{};
	route.target = *owner;
	//スレッド自身・親チャンネルのどちらかがセッション中継なら、同じ発言を二重に処理しない
	const bool overlaps = is_session_channel(place.channel_id) || (place.parent_id && is_session_channel(*place.parent_id));
	if (overlaps) {
		Route conflict;
		conflict.kind = RouteKind::conflict;
		conflict.target = *owner;
		return conflict;
	}
	route.kind = RouteKind::relay;
	return route;
}

} // namespace

Route route_chat_message(const std::vector<Target>& targets, const Place& place, const IsSessionChannel& is_session_channel) {
	return route_by_channels(targets, place, is_session_channel, chat_channels);
}

Route route_notice(const std::vector<Target>& targets, const Place& place, const IsSessionChannel& is_session_channel) {
	return route_by_channels(targets, place, is_session_channel, notice_channels);
}

} // namespace concordia::chat_relay
