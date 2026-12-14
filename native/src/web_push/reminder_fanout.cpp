#include "web_push/reminder_fanout.hpp"

namespace concordia::web_push {

ReminderDeliver make_reminder_delivery(ReminderFanout fanout) {
	auto gate = std::make_shared<ReminderPushGate>();
	return [fanout = std::move(fanout), gate](const control_cards::ReminderInput& input) -> std::optional<std::string> {
		std::optional<std::string> discord_channel;
		if (fanout.discord) discord_channel = fanout.discord(input);
		std::optional<DeliveryReport> pushed;
		if (fanout.push) {
			const auto notification = card_reminder_notification(input.card, input.text);
			if (notification && (!fanout.discord || gate->first_for(input.card))) {
				try {
					pushed = fanout.push(*notification);
				} catch (const std::exception&) {
					if (fanout.warn) fanout.warn("control card reminder to web push failed card=" + input.card.id);
				}
			}
		}
		if (fanout.discord) return discord_channel;
		if (pushed && pushed->attempted > 0) return std::string(kReminderChannel);
		return std::nullopt;
	};
}

} // namespace concordia::web_push
