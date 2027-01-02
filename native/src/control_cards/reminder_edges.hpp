// Domain: control-cards
// 催促の試作の端。DB、時計、送信、記録は、ここだけが呼ぶ。判断はしない (reminder_monad.hpp)。
#pragma once
#include "control_cards/reminder_monad.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>

namespace concordia::control_cards::monad {

//今の時刻と、深夜帯が終わる時刻。サーバーの現地時刻で見る (is_quiet_hours_local と同じ)
Time local_time(std::int64_t now_ms);

//Thread-safety: 1 本の糸から使う。接続はこの端だけの物を渡す (ほかの接続の書き込みは、表の版で気付く)
class ReminderEdges {
public:
	using Send = std::function<std::optional<std::string>(const Message&)>;	//届いた先。無ければ送れていない。例外は送れなかった訳になる
	ReminderEdges(lapilli::sqlite::Database db, Send send, std::function<Time()> clock, std::function<void(const std::string&)> warn);

	Version version();
	Snapshot peek();	//判定に使う列だけ。文字は読まない
	Snapshot read();	//文字も全部
	Time clock() { return clock_(); }
	Delivery send(const Message& message);
	void warn(const Warning& warning) { warn_(warning.text); }
	void keep_reminder(const Reminder& reminder);
	void keep_schedule(const Schedule& schedule);
	lapilli::sqlite::Transaction together() { return lapilli::sqlite::Transaction(db_); }

private:
	lapilli::sqlite::Database db_;
	std::int64_t written_ = 0;
	Send send_;
	std::function<Time()> clock_;
	std::function<void(const std::string&)> warn_;
};

} // namespace concordia::control_cards::monad
