// Domain: persistence
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::shared;

LAPILLI_TEST("ISO 8601 を epoch ミリ秒に (Date.parse と同じ値)") {
	LAPILLI_CHECK_EQ(parse_iso_ms("1970-01-01T00:00:00Z").value_or(-1), std::int64_t{0});
	LAPILLI_CHECK_EQ(parse_iso_ms("2026-12-14T09:00:00.000Z").value_or(-1), std::int64_t{1797238800000});
	LAPILLI_CHECK_EQ(parse_iso_ms("2026-12-14T18:00:00.000+09:00").value_or(-1), std::int64_t{1797238800000});
	LAPILLI_CHECK_EQ(parse_iso_ms("2026-12-14T09:00:00.5Z").value_or(-1), std::int64_t{1797238800500});
	LAPILLI_CHECK_EQ(parse_iso_ms("2024-02-29T00:00:00Z").value_or(-1), std::int64_t{1709164800000});
}

LAPILLI_TEST("時差なし・日付だけ・ありえない日付は受けない") {
	LAPILLI_CHECK(!parse_iso_ms("2026-12-14T09:00:00"));
	LAPILLI_CHECK(!parse_iso_ms("2026-12-14"));
	LAPILLI_CHECK(!parse_iso_ms("2025-02-29T00:00:00Z"));
	LAPILLI_CHECK(!parse_iso_ms("2026-13-01T00:00:00Z"));
	LAPILLI_CHECK(!parse_iso_ms("2026-12-14T09:00:00Zjunk"));
	LAPILLI_CHECK(!parse_iso_ms("2026-12-14T09:00:00.Z"));
}

LAPILLI_TEST("Date#toISOString と同じ形で書く") {
	LAPILLI_CHECK_EQ(format_iso_ms(1797238800500), std::string("2026-12-14T09:00:00.500Z"));
	LAPILLI_CHECK_EQ(format_iso_ms(0), std::string("1970-01-01T00:00:00.000Z"));
	LAPILLI_CHECK_EQ(format_iso_ms(parse_iso_ms("2000-03-01T23:59:59.999Z").value()), std::string("2000-03-01T23:59:59.999Z"));
}
