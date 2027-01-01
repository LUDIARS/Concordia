// Domain: event-feed
// @spec 出来事の一覧 / 3. 出せる出来事と、見せる範囲
#include "event_feed/event.hpp"

#include <algorithm>
#include <stdexcept>

namespace concordia::event_feed {

const std::vector<OriginRule>& origin_rules() {
	static const std::vector<OriginRule> kRules = {
		{Origin::nexus, "nexus", "sessions:read", Reach::own_site, {"session.started", "session.ended"}},
		{Origin::cloud, "cloud", "session-runs:read", Reach::managers, {"session.started", "session.ended", "session.lost"}},
		{Origin::github, "github", "prs:read", Reach::everyone, {"pr.merged"}},
		{Origin::revisor, "revisor", "prs:read", Reach::everyone, {"pr.merged"}},
		{Origin::excubitor, "excubitor", "services:read", Reach::managers, {"service.stopped", "service.recovered"}},
		{Origin::hub, "hub", "services:read", Reach::everyone, {"service.unreachable", "service.recovered"}},
		{Origin::cards, "cards", "cards:read", Reach::card_owner, {"card.raised", "card.closed"}},
		{Origin::loops, "loops", "loops:read", Reach::managers, {"loop.moved"}},
		{Origin::hooks, "hooks", "hooks:read", Reach::own_site, {"guard.denied", "guard.warned"}},
	};
	return kRules;
}

const OriginRule& rule_of(Origin origin) {
	const auto found = std::ranges::find(origin_rules(), origin, &OriginRule::origin);
	if (found == origin_rules().end()) throw std::logic_error("event origin has no rule");
	return *found;
}

const OriginRule* find_rule(std::string_view name) {
	const auto found = std::ranges::find(origin_rules(), name, &OriginRule::name);
	return found == origin_rules().end() ? nullptr : &*found;
}

} // namespace concordia::event_feed
