// Domain: control-cards
#include "control_cards/reminder_monad.hpp"

#include "control_cards/reminder.hpp"
#include "shared/text.hpp"

#include <algorithm>

namespace concordia::control_cards::monad {

namespace {

//16 枚ずつまとめて見て、1 枚も無ければ次へ進む。中の回は分岐が無く、コンパイラがまとめて計算する
constexpr std::size_t kBlock = 16;

//今送ってよいか。引き算は、まだ催促していない印 (いちばん小さい数) でも桁あふれしないように足し算で比べる
inline bool is_due(std::int64_t remind_at, std::int64_t last_sent_at, std::int64_t now_ms) {
	return remind_at <= now_ms && last_sent_at <= now_ms - kReminderMinIntervalMs;
}

} // namespace

std::int64_t wished_at(std::string_view source_kind, std::optional<std::int64_t> remind_at) {
	return is_proposal_card_source(source_kind) ? kNever : remind_at.value_or(kNever);
}

std::optional<Due> find_due(const Cards& cards, const Reminders& reminders, const Place& from, const Time& time) {
	if (time.quiet) return std::nullopt;
	const auto* remind_at = cards.remind_at.data();
	const auto* last_sent_at = reminders.last_sent_at.data();
	const std::size_t count = cards.remind_at.size();
	std::size_t card = from.card;
	for (; card + kBlock <= count; card += kBlock) {
		unsigned any = 0;
		for (std::size_t i = 0; i < kBlock; ++i) any |= static_cast<unsigned>(is_due(remind_at[card + i], last_sent_at[card + i], time.now_ms));
		if (any != 0) break;
	}
	for (; card < count; ++card) {
		if (is_due(remind_at[card], last_sent_at[card], time.now_ms)) return Due{card, time.now_ms, Place{card + 1}};
	}
	return std::nullopt;
}

Wake next_wake(const Cards& cards, const Reminders& reminders, const Time& time) {
	std::int64_t at = kNever;
	for (std::size_t card = 0; card < cards.remind_at.size(); ++card) {
		const auto sent = reminders.last_sent_at[card];
		at = std::min(at, std::max(cards.remind_at[card], sent == kNotYet ? kNotYet : sent + kReminderMinIntervalMs));
	}
	return Wake{time.quiet ? std::max(at, time.quiet_until_ms) : at};
}

Message write_message(const Cards& cards, const Due& due) {
	const auto read = [&](Field field) { return cards.read(due.card, field); };
	const auto filled = [&](Field field) { const auto value = read(field); return value && !value->empty(); };
	const auto assignee = read(Field::assignee);
	Message out;
	out.card_id = read(Field::id).value_or("");
	out.source_kind = read(Field::source_kind).value_or("");
	out.source_key = read(Field::source_key).value_or("");
	out.owner_user_id = read(Field::owner_user_id);
	out.mention_user_id = reminder_mention(assignee ? std::optional<std::string>(*assignee) : std::nullopt);
	const std::int64_t hours = std::max<std::int64_t>(0, (due.at - cards.raised_at[due.card]) / 3'600'000);
	std::string text = "⏰ 管制カードの催促 (";
	text += cards.human_action[due.card] != 0 ? "人間のアクション" : "人間の判断";
	text += "、" + std::to_string(hours) + " 時間経過";
	if (filled(Field::project)) text.append("、").append(*read(Field::project));
	text += ")";
	if (filled(Field::assignee) && !out.mention_user_id) text += " 担当: " + shared::clip_text(*assignee, 100);
	const auto body = shared::clip_text(read(Field::reminder_text).value_or(read(Field::summary).value_or("")), 400);
	if (!body.empty()) text += "\n" + body;
	if (filled(Field::link)) text.append("\n回答先: ").append(*read(Field::link));
	out.text = neutralize_mentions(text);
	return out;
}

std::optional<Warning> complain(const Message& message, const Delivery& delivery) {
	if (!delivery.error) return std::nullopt;
	return Warning{"control card reminder failed card=" + std::string(message.card_id) + ": " + *delivery.error};
}

std::optional<Reminder> note(const Due& due, const Message& message, const Delivery& delivery) {
	if (!delivery.channel) return std::nullopt;
	return Reminder{std::string(message.card_id), due.at, *delivery.channel, message.text};
}

Schedule put_off(const Reminder& reminder) { return Schedule{reminder.card_id, next_remind_at(reminder.sent_at), reminder.sent_at}; }

} // namespace concordia::control_cards::monad
