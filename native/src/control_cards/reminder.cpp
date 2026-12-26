// Domain: control-cards
#include "control_cards/reminder.hpp"

#include "shared/text.hpp"

#include <ctime>
#include <regex>

namespace concordia::control_cards {

const char* reminder_decision_name(ReminderDecision decision) {
	switch (decision) {
	case ReminderDecision::send: return "send";
	case ReminderDecision::closed: return "closed";
	case ReminderDecision::proposal_card: return "proposal_card";
	case ReminderDecision::not_due: return "not_due";
	case ReminderDecision::too_soon: return "too_soon";
	case ReminderDecision::quiet_hours: return "quiet_hours";
	}
	return "send";
}

bool is_proposal_card_source(std::string_view source_kind) {
	return source_kind == "owner-task" || source_kind == "kaizen-proposal" || source_kind == "agent-proposal";
}

ReminderDecision decide_reminder(const ControlCard& card, std::optional<std::int64_t> last_sent_at, std::int64_t now_ms, bool quiet) {
	if (card.state != CardState::open) return ReminderDecision::closed;
	if (is_proposal_card_source(card.source_kind)) return ReminderDecision::proposal_card;
	if (!card.remind_at || *card.remind_at > now_ms) return ReminderDecision::not_due;
	if (last_sent_at && now_ms - *last_sent_at < kReminderMinIntervalMs) return ReminderDecision::too_soon;
	if (quiet) return ReminderDecision::quiet_hours;
	return ReminderDecision::send;
}

std::int64_t next_remind_at(std::int64_t now_ms) { return now_ms + std::max(kReminderRepeatMs, kReminderMinIntervalMs); }

std::string neutralize_mentions(std::string_view text) {
	static const std::regex everyone("@(everyone|here)", std::regex::ECMAScript | std::regex::icase);
	static const std::regex user("<@[!&]?([0-9]+)>");
	//U+200B (ゼロ幅空白) を @ の後ろに挟む (TS 版と同じ)
	std::string out = std::regex_replace(std::string(text), everyone, "@\xE2\x80\x8B$1");
	return std::regex_replace(out, user, "@\xE2\x80\x8B$1");
}

std::optional<std::string> reminder_mention(const std::optional<std::string>& assignee) {
	static const std::regex id("^[0-9]{17,20}$");
	if (assignee && std::regex_match(*assignee, id)) return assignee;
	return std::nullopt;
}

std::string render_reminder(const ControlCard& card, std::int64_t now_ms, std::int64_t raised_at) {
	const char* kind = card.card_kind == CardKind::human_action ? "人間のアクション" : "人間の判断";
	const std::int64_t hours = std::max<std::int64_t>(0, (now_ms - raised_at) / 3'600'000);
	std::string head = "⏰ 管制カードの催促 (" + std::string(kind) + "、" + std::to_string(hours) + " 時間経過";
	if (card.project && !card.project->empty()) head += "、" + *card.project;
	head += ")";
	if (card.assignee && !card.assignee->empty() && !reminder_mention(card.assignee)) head += " 担当: " + shared::clip_text(*card.assignee, 100);
	std::string out = head;
	const std::string body = shared::clip_text(card.reminder_text ? *card.reminder_text : card.summary, 400);
	if (!body.empty()) out += "\n" + body;
	if (card.link && !card.link->empty()) out += "\n回答先: " + *card.link;
	return neutralize_mentions(out);
}

bool is_quiet_hours_local(std::int64_t now_ms) {
	const std::time_t seconds = static_cast<std::time_t>(now_ms / 1000);
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &seconds);
#else
	localtime_r(&seconds, &local);
#endif
	return local.tm_hour >= 23 || local.tm_hour < 5;
}

std::vector<std::string> run_reminders(const ReminderPorts& ports) {
	std::vector<std::string> sent;
	for (const auto& card : ports.repo.list_open()) {
		const auto now = ports.now();
		const auto last_sent_at = is_proposal_card_source(card.source_kind) ? std::nullopt : ports.repo.last_reminder_at(card.id);
		const auto decision = decide_reminder(card, last_sent_at, now, ports.is_quiet(now));
		if (decision != ReminderDecision::send) continue;
		const std::string text = render_reminder(card, now, card.raised_at);
		std::optional<std::string> channel;
		try {
			channel = ports.deliver(ReminderInput{card, text, reminder_mention(card.assignee)});
		} catch (const std::exception& error) {
			ports.warn("control card reminder failed card=" + card.id + ": " + error.what());
		}
		if (!channel) continue;
		ports.repo.record_reminder(card.id, now, *channel, text);
		ports.repo.reschedule(card.id, next_remind_at(now), now);
		sent.push_back(card.id);
	}
	return sent;
}

} // namespace concordia::control_cards
