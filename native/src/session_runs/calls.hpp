// Domain: session-runs
// 起動役とランナーの口の名前 (spec/feature/session-runs.md 第 8 章)。台帳を持たない側 (ワーカー用 Cc) も使うので、台帳を取り込まない。
#pragma once
#include <optional>
#include <string_view>

namespace concordia::session_runs {

enum class LauncherCall { Reserved, Launch, Receipt };
enum class AttemptCall { Claim, Report, Finish };
//道の最後の 1 節と同じ名前。Reserved は "reserved"
std::string_view name_of(LauncherCall value);
std::string_view name_of(AttemptCall value);
std::optional<LauncherCall> parse_launcher_call(std::string_view text);
std::optional<AttemptCall> parse_attempt_call(std::string_view text);

} // namespace concordia::session_runs
