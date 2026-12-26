// Domain: parttimer-review-scheduling
// 定時ジョブの予定の時刻 (日本時間)。TS 版は croner を Asia/Tokyo で使う。日本時間は夏時間が無いので、9 時間のずれだけで計算する。
// 読むのは 5 欄 (分 時 日 月 曜日) の、* と数と , の並びだけ。使わない書き方は受けない。
// Thread-safety: 純関数だけ
#pragma once
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace concordia::cron {

struct Schedule {
	std::set<int> minutes, hours, days, months, weekdays;	//空は「いつでも」。weekdays は 0 が日曜
};
Schedule parse_schedule(std::string_view expression);	//読めなければ std::invalid_argument

//(after, until] の間で一番新しい予定の時刻 (ミリ秒)。無ければ nullopt
std::optional<std::int64_t> last_fire(const Schedule& schedule, std::int64_t after, std::int64_t until);

std::string jst_date(std::int64_t ms);	//YYYY-MM-DD
std::string jst_minute(std::int64_t ms);	//YYYY-MM-DDTHH:MM

} // namespace concordia::cron
