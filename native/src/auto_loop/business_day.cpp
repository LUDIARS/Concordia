// Domain: auto-loop
#include "auto_loop/business_day.hpp"

#include "shared/iso_time.hpp"

namespace concordia::auto_loop {

namespace {
constexpr std::int64_t kBusinessShiftMs = (9 - 4) * 60LL * 60 * 1000;	//日本時間 (+9) から、締めの 4 時間を引く
}

std::string business_date(std::int64_t now_ms) { return shared::format_iso_ms(now_ms + kBusinessShiftMs).substr(0, 10); }

} // namespace concordia::auto_loop
