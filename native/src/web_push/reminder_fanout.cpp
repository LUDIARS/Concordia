// Domain: session-message-webui
#include "web_push/reminder_fanout.hpp"

namespace concordia::web_push {

ReminderDeliver make_reminder_delivery(ReminderFanout fanout) {
	auto push_gate = std::make_shared<ReminderPushGate>();
	auto slack_gate = std::make_shared<ReminderPushGate>();
	return [fanout = std::move(fanout), push_gate, slack_gate](const control_cards::ReminderInput& input) -> std::optional<std::string> {
		const auto push = [&fanout, &input](const Notification& notification) -> std::optional<DeliveryReport> {
			try {
				return fanout.push(notification);
			} catch (const std::exception&) {
				if (fanout.warn) fanout.warn("control card reminder to web push failed card=" + input.card.id);
				return std::nullopt;
			}
		};
		//持ち主のカードの届け先は本人の購読だけ (無ければ記録せず、次の回にまた見る)
		if (input.card.owner_user_id) {
			const auto notification = fanout.push ? card_reminder_notification(input.card, input.text) : std::nullopt;
			const auto report = notification ? push(*notification) : std::nullopt;
			return report && report->attempted > 0 ? std::optional<std::string>(kReminderChannel) : std::nullopt;
		}
		std::optional<std::string> discord_channel;
		if (fanout.discord) discord_channel = fanout.discord(input);
		//Slack は Discord が無ければ記録を決める届け先、あれば写し
		bool slack_sent = false;
		if (fanout.slack && (!fanout.discord || slack_gate->first_for(input.card))) {
			try {
				slack_sent = fanout.slack(input);
			} catch (const std::exception&) {
				if (fanout.warn) fanout.warn("control card reminder to slack failed card=" + input.card.id);
			}
		}
		std::optional<DeliveryReport> pushed;
		if (fanout.push) {
			const auto notification = card_reminder_notification(input.card, input.text);
			const bool primary = !fanout.discord && !fanout.slack;
			if (notification && (primary || push_gate->first_for(input.card))) pushed = push(*notification);
		}
		if (fanout.discord) return discord_channel;
		if (fanout.slack) return slack_sent ? std::optional<std::string>(std::string(kSlackReminderChannel)) : std::nullopt;
		if (pushed && pushed->attempted > 0) return std::string(kReminderChannel);
		return std::nullopt;
	};
}

} // namespace concordia::web_push
