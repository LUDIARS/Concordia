// Domain: daily-goal-run
// 業務日・締切・設定・9 時の知らせの判断 (TS 版 src/daily-goal-run/{business-day,deadline-policy,config,reminder-policy}.ts)。
// 業務日は境界 (既定 04:00) から翌日の境界まで。日付は始まりの境界の日付で、時刻はこの機械の現地時刻。
// Thread-safety: 純関数だけ
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::daily_goals {

inline constexpr std::string_view kDefaultBoundary = "04:00";
inline constexpr std::string_view kDefaultReminder = "09:00";

struct WallClock {
	int hour = 0;
	int minute = 0;
	bool operator==(const WallClock&) const = default;
};
//"HH:MM"。形が違えば fallback
WallClock parse_clock(std::string_view value, std::string_view fallback);
std::string format_clock(const WallClock& clock);
//epoch ms の現地時刻
WallClock wall_clock(std::int64_t at);

std::string local_date(std::int64_t at);	//YYYY-MM-DD
std::string add_days(const std::string& date, int days);
//その日付の現地時刻 HH:MM の epoch ms
std::int64_t local_time_on(const std::string& date, std::string_view clock, std::string_view fallback = kDefaultBoundary);

//at が入る業務日
std::string business_date_of(std::int64_t at, std::string_view boundary);
//翌日の境界
std::int64_t deadline_of(const std::string& business_date, std::string_view boundary);
//"10/11 04:00"
std::string describe_deadline(const std::string& business_date, std::string_view boundary);
bool is_past_deadline(const std::string& business_date, std::int64_t now, std::string_view boundary);
//締切の前 30 分以内か
bool is_near_deadline(const std::string& business_date, std::int64_t at, std::string_view boundary);

struct Config {
	std::int64_t checkpoint_minutes = 60;
	std::string boundary = std::string(kDefaultBoundary);
	std::string reminder = std::string(kDefaultReminder);
};
//設定の表 (schema_meta) から。おかしな値は既定にする
Config read_config(const std::function<std::optional<std::string>(const std::string& key)>& get);

struct ReminderInput {
	std::int64_t now = 0;
	std::int64_t reminder_at = 0;
	std::int64_t deadline_at = 0;
	std::string reminder_state = "none";
	bool has_goal = false;
	bool has_draft = false;
	bool no_goal = false;
};
//ゴール・下書き・目標なしが 1 件も無く、まだ知らせていない日の、時刻から締切までだけ
bool should_remind(const ReminderInput& input);

} // namespace concordia::daily_goals
