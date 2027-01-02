// Domain: control-cards
#include "control_cards/reminder_edges.hpp"

#include <ctime>
#include <exception>

namespace concordia::control_cards::monad {

using lapilli::sqlite::Statement;

namespace {

//並びは今の実装の list_open と同じ
constexpr std::string_view kColumns = "SELECT c.source_kind, c.remind_at, (SELECT MAX(r.sent_at) FROM control_card_reminders r WHERE r.card_id = c.id), c.raised_at, c.card_kind = 'human_action'";
constexpr std::string_view kTexts = ", c.id, c.source_kind, c.source_key, c.summary, c.reminder_text, c.link, c.project, c.assignee, c.owner_user_id";
constexpr std::string_view kFrom = " FROM control_cards c WHERE c.state = 'open' ORDER BY c.raised_at ASC, c.id ASC";
constexpr int kFirstText = 5;

Snapshot read_cards(lapilli::sqlite::Database& db, bool texts) {
	Snapshot out;
	auto& cards = out.cards;
	auto statement = db.prepare(std::string(kColumns) + std::string(texts ? kTexts : std::string_view()) + std::string(kFrom));
	statement.for_each([&](const Statement& row) {
		cards.remind_at.push_back(wished_at(row.column_text(0), row.column_optional<std::int64_t>(1)));
		out.reminders.last_sent_at.push_back(row.column_is_null(2) ? kNotYet : row.column_int64(2));
		cards.raised_at.push_back(row.column_int64(3));
		cards.human_action.push_back(static_cast<std::uint8_t>(row.column_int64(4)));
		if (!texts) return;
		for (int field = 0; field < static_cast<int>(Field::count); ++field) {
			if (row.column_is_null(kFirstText + field)) {
				cards.spans.push_back(Span{});
				continue;
			}
			const auto text = row.column_text(kFirstText + field);
			cards.spans.push_back(Span{static_cast<std::uint32_t>(cards.text.size()), static_cast<std::uint32_t>(text.size())});
			cards.text += text;
		}
	});
	return out;
}

std::tm local_of(std::int64_t now_ms) {
	const auto seconds = static_cast<std::time_t>(now_ms / 1000);
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &seconds);
#else
	localtime_r(&seconds, &local);
#endif
	return local;
}

} // namespace

Time local_time(std::int64_t now_ms) {
	auto local = local_of(now_ms);
	if (local.tm_hour < 23 && local.tm_hour >= 5) return Time{now_ms, false, 0};
	if (local.tm_hour >= 23) ++local.tm_mday;
	local.tm_hour = 5;
	local.tm_min = local.tm_sec = 0;
	local.tm_isdst = -1;
	return Time{now_ms, true, static_cast<std::int64_t>(std::mktime(&local)) * 1000};
}

ReminderEdges::ReminderEdges(lapilli::sqlite::Database db, Send send, std::function<Time()> clock, std::function<void(const std::string&)> warn)
	: db_(std::move(db)), send_(std::move(send)), clock_(std::move(clock)), warn_(std::move(warn)) {}

Version ReminderEdges::version() {
	auto statement = db_.prepare("PRAGMA data_version");	//ほかの接続が書くと変わる
	return Version{statement.first([](const Statement& row) { return row.column_int64(0); }).value_or(0), written_};
}

Snapshot ReminderEdges::peek() { return read_cards(db_, false); }
Snapshot ReminderEdges::read() { return read_cards(db_, true); }

Delivery ReminderEdges::send(const Message& message) {
	try {
		return Delivery{send_(message), std::nullopt};
	} catch (const std::exception& error) {
		return Delivery{std::nullopt, error.what()};
	}
}

void ReminderEdges::keep_reminder(const Reminder& reminder) {
	auto statement = db_.prepare("INSERT INTO control_card_reminders (card_id, sent_at, channel, text) VALUES (?, ?, ?, ?)");
	statement.bind_all(reminder.card_id, reminder.sent_at, reminder.channel, reminder.text);
	statement.run();
	++written_;
}

void ReminderEdges::keep_schedule(const Schedule& schedule) {
	auto statement = db_.prepare("UPDATE control_cards SET remind_at = ?, updated_at = ? WHERE id = ? AND state = 'open'");
	statement.bind_all(schedule.remind_at, schedule.decided_at, schedule.card_id);
	statement.run();
	++written_;
}

} // namespace concordia::control_cards::monad
