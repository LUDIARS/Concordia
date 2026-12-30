// Domain: daily-goal-run
#include "daily_goals/service.hpp"

#include "daily_goals/texts.hpp"

namespace concordia::daily_goals {

std::string goal_card_id(const std::string& goal_id) { return "goal-" + goal_id; }
std::string reminder_card_id(const std::string& date) { return "reminder-" + date; }
std::string summary_card_id(const std::string& date) { return "summary-" + date; }

void Service::log(const std::string& text) const {
	if (ports_.log) ports_.log("daily goal " + text);
}

void Service::touch(const std::string& goal_id, const std::string& line) {
	goals.add_timeline(goal_id, clock_.now_ms(), line);
	goals.touch_card(goal_card_id(goal_id), "goal", goal_id);
}

void Service::tick(std::int64_t now) {
	close_due_days(now);
	run_due_checkpoints(now);
	remind_if_due(now);
}

std::optional<Json> Service::detail(const std::string& goal_id) {
	const auto goal = goals.find(goal_id);
	if (!goal) return std::nullopt;
	const auto card = goals.card(goal_card_id(goal_id));
	return Json{{"goal", to_json(*goal)}, {"checkpoints", list_json(goals.checkpoints(goal_id))}, {"timeline", list_json(goals.timeline(goal_id))},
		{"card", card ? to_json(*card) : Json(nullptr)}, {"alerts", list_json(alerts.by_goal(goal_id))}};
}

Json Service::day_detail(const std::string& date) {
	const auto day = days.find(date);
	return Json{{"day", day ? to_json(*day) : Json(nullptr)}, {"goals", list_json(goals.on_date(date))}, {"drafts", list_json(drafts.on_date(date))}};
}

std::optional<Json> Service::card_message(const Card& card, std::int64_t now) {
	if (card.kind == "reminder") return reminder_card(card.id, card.ref_id);
	if (card.kind == "summary") {
		const auto day = days.find(card.ref_id);
		return day ? std::optional(day_summary_card(card.id, *day, goals.on_date(card.ref_id))) : std::nullopt;
	}
	const auto goal = card.kind == "goal" ? goals.find(card.ref_id) : std::nullopt;
	if (!goal) return std::nullopt;
	return goal_card(card.id, {*goal, goals.checkpoints(goal->id), goals.timeline(goal->id), now, ports_.config().boundary});
}

void Service::card_delivered(const std::string& card_id, std::int64_t revision, const std::string& channel_id, const std::string& message_id, std::int64_t now) {
	goals.save_card(card_id, revision, channel_id, message_id);
	const auto card = goals.card(card_id);
	if (card && card->kind == "reminder") days.reminder_posted(card->ref_id, message_id, now);
	if (card && card->kind == "summary") days.advance_close(card->ref_id, "journaled", "posted", now);
}

std::optional<AlertTarget> Service::alert_target(const Alert& alert) {
	const auto goal = goals.find(alert.goal_id);
	if (!goal) return std::nullopt;
	const auto draft = goal->source_message_id ? drafts.by_source(*goal->source_message_id) : std::nullopt;
	const auto card = goals.card(goal_card_id(goal->id));
	return AlertTarget{draft ? draft->thread_id : std::nullopt, card ? card->message_id : std::nullopt};
}

void Service::remind_if_due(std::int64_t now) {
	const auto config = ports_.config();
	const auto date = business_date_of(now, config.boundary);
	const auto day = days.find(date);
	ReminderInput input;
	input.now = now;
	input.reminder_at = local_time_on(date, config.reminder);
	input.deadline_at = deadline_of(date, config.boundary);
	if (day) input.reminder_state = day->reminder_state;
	input.has_goal = !goals.on_date(date).empty();
	input.has_draft = !drafts.on_date(date).empty();
	input.no_goal = day && day->no_goal_at;
	if (should_remind(input) && days.claim_reminder(date, now)) goals.touch_card(reminder_card_id(date), "reminder", date);
}

} // namespace concordia::daily_goals
