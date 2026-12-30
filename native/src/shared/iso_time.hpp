// Domain: persistence
// ISO 8601 の時刻 (hub-status の observedAt / since) と epoch ミリ秒の変換。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::shared {

//"YYYY-MM-DDTHH:MM:SS(.fff...)?(Z|±HH:MM)" を受け付ける。時差なし・日付だけ・範囲外は nullopt
std::optional<std::int64_t> parse_iso_ms(std::string_view text);

//epoch ミリ秒 → "YYYY-MM-DDTHH:MM:SS.sssZ" (Date#toISOString と同じ形)
std::string format_iso_ms(std::int64_t epoch_ms);

//今の時刻 (epoch ミリ秒)
std::int64_t now_ms();

} // namespace concordia::shared
