// Domain: control-cards
// 管制カードの催促を、窓の無い行動 (MONAD) に分けた試作。今の実装は control_cards/reminder.hpp で、本番はそちらのまま。
// ここの関数は、渡された値だけを見て次の値を返す。DB、時計、送信、記録を呼ばない (CTest の windowless が、外を呼ぶ記号の無い事を見る)。
// つなぐのは宣言 monad/harmony/card-reminder.harmony.json で、組み立ての時に C++ になる。端 (DB、時計、送信) は reminder_edges.hpp にある。
//   持ち主: 催促の記録は催促の MONAD、カードの予定はカードの MONAD。相手の値は見るだけで、書くのは自分の値だけ
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::control_cards::monad {

inline constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max();	//予定が無い
inline constexpr std::int64_t kNotYet = std::numeric_limits<std::int64_t>::min();	//まだ催促していない

//端の時計が言う今。深夜帯かどうかは時差の表 (外の物) で決まるので、時計の側が言う
struct Time {
	std::int64_t now_ms = 0;
	bool quiet = false;
	std::int64_t quiet_until_ms = 0;	//quiet の時だけ。深夜帯が終わる時刻
};

enum class Field { id, source_kind, source_key, summary, reminder_text, link, project, assignee, owner_user_id, count };
struct Span {
	std::uint32_t at = 0, size = kNone;
	static constexpr std::uint32_t kNone = 0xffffffff;	//値が無い (NULL)
};

//開いているカードの様相と実体。項目ごとに 1 列で、並びは出た順。判定は先の 2 列だけを回す
struct Cards {
	std::vector<std::int64_t> remind_at;	//予定が無い物と、起動の提案を写した物 (個別に催促しない) は kNever
	std::vector<std::int64_t> raised_at;
	std::vector<std::uint8_t> human_action;
	std::string text;	//文字の項目は、全部のカードの分を 1 つにつなげて持つ
	std::vector<Span> spans;	//カードごとに Field::count 個

	[[nodiscard]] std::optional<std::string_view> read(std::size_t card, Field field) const {
		const auto span = spans[card * static_cast<std::size_t>(Field::count) + static_cast<std::size_t>(field)];
		return span.size == Span::kNone ? std::nullopt : std::optional(std::string_view(text).substr(span.at, span.size));
	}
};

//カードごとの、最後に催促した時刻。並びは Cards と同じ
struct Reminders {
	std::vector<std::int64_t> last_sent_at;
};

struct Snapshot {
	Cards cards;
	Reminders reminders;
};

//表が最後に変わった印。中身は見ずに、変わったかどうかだけを比べる
struct Version {
	std::int64_t outside = 0, inside = 0;
	friend bool operator==(const Version&, const Version&) = default;
};

//どこまで見たか
struct Place {
	std::size_t card = 0;
};
//催促する 1 枚と、次に見る所
struct Due {
	std::size_t card = 0;
	std::int64_t at = 0;
	Place next;
};
//これより前に見直しても、催促する物は無い
struct Wake {
	std::int64_t at = 0;
};

//送り手に渡す物。id などは Snapshot の中を指す
struct Message {
	std::string_view card_id, source_kind, source_key;
	std::optional<std::string_view> owner_user_id;
	std::string text;
	std::optional<std::string> mention_user_id;
};
//送り手の答え。届いた先が無ければ送れていない
struct Delivery {
	std::optional<std::string> channel;
	std::optional<std::string> error;
};
struct Warning {
	std::string text;
};
//催促の記録 1 件
struct Reminder {
	std::string card_id;
	std::int64_t sent_at = 0;
	std::string channel, text;
};
//カードの次の予定
struct Schedule {
	std::string card_id;
	std::int64_t remind_at = 0, decided_at = 0;
};

//カードを列に並べる時の予定。起動の提案を写したカードは個別に催促しないので、予定の無い物にする
std::int64_t wished_at(std::string_view source_kind, std::optional<std::int64_t> remind_at);

// 催促の MONAD
std::optional<Due> find_due(const Cards& cards, const Reminders& reminders, const Place& from, const Time& time);
Wake next_wake(const Cards& cards, const Reminders& reminders, const Time& time);
Message write_message(const Cards& cards, const Due& due);
std::optional<Warning> complain(const Message& message, const Delivery& delivery);
std::optional<Reminder> note(const Due& due, const Message& message, const Delivery& delivery);
// カードの MONAD
Schedule put_off(const Reminder& reminder);

} // namespace concordia::control_cards::monad
