// Domain: auto-loop
// オートループの日報の日付の決まり (TS 版 src/auto-loop/policy.ts。CC-AL-INV-06)。
// Thread-safety: 純関数だけ。
#pragma once
#include <cstdint>
#include <string>

namespace concordia::auto_loop {

inline constexpr const char* kReportTime = "04:00";
//日本時間の 4:00 で区切った日付 (YYYY-MM-DD)
std::string business_date(std::int64_t now_ms);

} // namespace concordia::auto_loop
