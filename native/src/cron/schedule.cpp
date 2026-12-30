// Domain: parttimer-review-scheduling
// @spec 定時ジョブの外部エージェント委託
#include "cron/schedule.hpp"

#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>

#include <chrono>
#include <stdexcept>
#include <vector>

namespace concordia::cron {

namespace {

constexpr std::int64_t kMinute = 60'000;
constexpr std::int64_t kOffset = 9 * 60 * kMinute;

std::set<int> field(const std::string& text, int low, int high) {
	std::set<int> out;
	if (text == "*") return out;
	for (const auto& part : lapilli::text::split(text, ',')) {
		if (part.empty() || part.size() > 2 || part.find_first_not_of("0123456789") != std::string::npos) throw std::invalid_argument("unsupported cron field: " + text);
		const int value = shared::require_integer<int>(part);
		if (value < low || value > high) throw std::invalid_argument("cron field out of range: " + text);
		out.insert(value);
	}
	return out;
}

bool matches(const Schedule& schedule, std::int64_t ms) {
	using namespace std::chrono;
	const auto at = sys_time<milliseconds>(milliseconds(ms + kOffset));
	const auto day = floor<days>(at);
	const year_month_day date(day);
	const hh_mm_ss time(floor<minutes>(at - day));
	const auto has = [](const std::set<int>& allowed, int value) { return allowed.empty() || allowed.contains(value); };
	if (!has(schedule.minutes, static_cast<int>(time.minutes().count())) || !has(schedule.hours, static_cast<int>(time.hours().count())) ||
		!has(schedule.months, static_cast<int>(static_cast<unsigned>(date.month())))) return false;
	const bool on_day = has(schedule.days, static_cast<int>(static_cast<unsigned>(date.day())));
	const bool on_weekday = has(schedule.weekdays, static_cast<int>(weekday(day).c_encoding()));
	//日と曜日を両方決めたら、どちらかに当たれば動く (cron の決まり)
	return schedule.days.empty() || schedule.weekdays.empty() ? on_day && on_weekday : on_day || on_weekday;
}

} // namespace

Schedule parse_schedule(std::string_view expression) {
	const auto parts = lapilli::text::split(expression, ' ');
	if (parts.size() != 5) throw std::invalid_argument("cron expression needs 5 fields");
	return {field(parts[0], 0, 59), field(parts[1], 0, 23), field(parts[2], 1, 31), field(parts[3], 1, 12), field(parts[4], 0, 6)};
}

std::optional<std::int64_t> last_fire(const Schedule& schedule, std::int64_t after, std::int64_t until) {
	for (auto at = until - until % kMinute; at > after; at -= kMinute) {
		if (matches(schedule, at)) return at;
	}
	return std::nullopt;
}

std::string jst_minute(std::int64_t ms) { return shared::format_iso_ms(ms + kOffset).substr(0, 16); }
std::string jst_date(std::int64_t ms) { return jst_minute(ms).substr(0, 10); }

} // namespace concordia::cron
