// Domain: daily-goal-run
#include "daily_goals/day.hpp"

#include "http/taskflow_routes.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace concordia::daily_goals {

namespace {

constexpr std::int64_t kMinuteMs = 60'000;
constexpr std::int64_t kNearMinutes = 30;

bool digit(char c) { return c >= '0' && c <= '9'; }

std::optional<WallClock> try_clock(std::string_view raw) {
	const auto text = lapilli::text::js_trim(raw);
	const auto colon = text.find(':');
	if ((colon != 1 && colon != 2) || text.size() != colon + 3) return std::nullopt;
	WallClock out;
	for (std::size_t i = 0; i < text.size(); ++i) {
		if (i == colon) continue;
		if (!digit(text[i])) return std::nullopt;
		auto& part = i < colon ? out.hour : out.minute;
		part = part * 10 + (text[i] - '0');
	}
	return out.hour <= 23 && out.minute <= 59 ? std::optional(out) : std::nullopt;
}

std::tm local_tm(std::int64_t at) {
	const auto seconds = static_cast<std::time_t>(at >= 0 ? at / 1000 : -((-at + 999) / 1000));
	std::tm out{};
#ifdef _WIN32
	localtime_s(&out, &seconds);
#else
	localtime_r(&seconds, &out);
#endif
	return out;
}

struct Ymd {
	int year = 0;
	int month = 1;
	int day = 1;
};
//"年-月-日"。読めた所までを入れ、残りは既定のまま
Ymd parse_date(std::string_view date) {
	Ymd out;
	std::size_t from = 0;
	for (int* const field : {&out.year, &out.month, &out.day}) {
		const auto end = std::min(date.find_first_not_of("0123456789", from), date.size());
		const auto value = shared::parse_integer<int>(date.substr(from, end - from));
		if (!value) return out;
		*field = *value;
		if (end == date.size() || date[end] != '-') return out;
		from = end + 1;
	}
	return out;
}

//JS の new Date(年, 月, 日, 時, 分) と同じく、はみ出した日は繰り上げる
std::int64_t local_ms(const Ymd& date, int days, const WallClock& clock) {
	std::tm tm{};
	tm.tm_year = date.year - 1900;
	tm.tm_mon = date.month - 1;
	tm.tm_mday = date.day + days;
	tm.tm_hour = clock.hour;
	tm.tm_min = clock.minute;
	tm.tm_isdst = -1;
	return static_cast<std::int64_t>(std::mktime(&tm)) * 1000;
}

} // namespace

WallClock parse_clock(std::string_view value, std::string_view fallback) {
	if (const auto clock = try_clock(value)) return *clock;
	return try_clock(fallback).value_or(WallClock{});
}

std::string format_clock(const WallClock& clock) {
	std::array<char, 16> text{};
	std::snprintf(text.data(), text.size(), "%02d:%02d", clock.hour, clock.minute);
	return text.data();
}

WallClock wall_clock(std::int64_t at) {
	const auto tm = local_tm(at);
	return {tm.tm_hour, tm.tm_min};
}

std::string local_date(std::int64_t at) {
	const auto tm = local_tm(at);
	std::array<char, 40> text{};
	std::snprintf(text.data(), text.size(), "%d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	return text.data();
}

std::string add_days(const std::string& date, int days) { return local_date(local_ms(parse_date(date), days, {12, 0})); }

std::int64_t local_time_on(const std::string& date, std::string_view clock, std::string_view fallback) { return local_ms(parse_date(date), 0, parse_clock(clock, fallback)); }

std::string business_date_of(std::int64_t at, std::string_view boundary) {
	const auto today = local_date(at);
	return at < local_time_on(today, boundary) ? add_days(today, -1) : today;
}

std::int64_t deadline_of(const std::string& business_date, std::string_view boundary) { return local_time_on(add_days(business_date, 1), boundary); }

std::string describe_deadline(const std::string& business_date, std::string_view boundary) {
	const auto next = parse_date(add_days(business_date, 1));
	return std::to_string(next.month) + "/" + std::to_string(next.day) + " " + format_clock(parse_clock(boundary, kDefaultBoundary));
}

bool is_past_deadline(const std::string& business_date, std::int64_t now, std::string_view boundary) { return now >= deadline_of(business_date, boundary); }

bool is_near_deadline(const std::string& business_date, std::int64_t at, std::string_view boundary) {
	const auto deadline = deadline_of(business_date, boundary);
	return at < deadline && deadline - at <= kNearMinutes * kMinuteMs;
}

Config read_config(const std::function<std::optional<std::string>(const std::string& key)>& get) {
	Config out;
	const auto minutes = http::js_number(get("admin.daily_goal_checkpoint_minutes").value_or("")).value_or(0);
	if (std::floor(minutes) == minutes && minutes >= 5 && minutes <= 24 * 60) out.checkpoint_minutes = static_cast<std::int64_t>(minutes);
	out.boundary = format_clock(parse_clock(get("admin.daily_goal_day_boundary").value_or(""), kDefaultBoundary));
	out.reminder = format_clock(parse_clock(get("admin.daily_goal_reminder_time").value_or(""), kDefaultReminder));
	return out;
}

bool should_remind(const ReminderInput& input) {
	if (input.reminder_state != "none" || input.has_goal || input.has_draft || input.no_goal) return false;
	return input.now >= input.reminder_at && input.now < input.deadline_at;
}

} // namespace concordia::daily_goals
