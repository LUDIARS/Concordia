// Domain: persistence
// 表示用の文字列 (TS 版 clipText と同じ詰め方) と ID、文字列から数への変換
#include "shared/number_text.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <cstdint>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>

using concordia::shared::clip_text;
using concordia::shared::parse_integer;
using concordia::shared::parse_number;
using concordia::shared::random_uuid;
using concordia::shared::require_integer;

LAPILLI_TEST("空白の並びを 1 つにし、前後を落とす") {
	LAPILLI_CHECK_EQ(clip_text("  a \t\n b  ", 10), std::string("a b"));
	//全角の空白と NBSP も JS の \s
	LAPILLI_CHECK_EQ(clip_text("\xE3\x80\x80x\xC2\xA0y", 10), std::string("x y"));
	LAPILLI_CHECK_EQ(clip_text("   ", 10), std::string());
}

LAPILLI_TEST("コードポイントで数え、超えたら max - 1 個と「…」") {
	LAPILLI_CHECK_EQ(clip_text("abc", 3), std::string("abc"));
	LAPILLI_CHECK_EQ(clip_text("abcd", 3), std::string("ab\xE2\x80\xA6"));
	//「仕様の選択」は 5 コードポイント
	LAPILLI_CHECK_EQ(clip_text("仕様の選択", 5), std::string("仕様の選択"));
	LAPILLI_CHECK_EQ(clip_text("仕様の選択", 4), std::string("仕様の\xE2\x80\xA6"));
	//サロゲートペアになる文字も 1 個
	LAPILLI_CHECK_EQ(clip_text("\xF0\x9F\x98\x80\xF0\x9F\x98\x80x", 2), std::string("\xF0\x9F\x98\x80\xE2\x80\xA6"));
}

LAPILLI_TEST("UUID v4 の形で、毎回違う") {
	const std::regex form("^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
	std::set<std::string> seen;
	for (int i = 0; i < 50; ++i) {
		const std::string id = random_uuid();
		LAPILLI_CHECK(std::regex_match(id, form));
		seen.insert(id);
	}
	LAPILLI_CHECK_EQ(seen.size(), std::size_t(50));
}

LAPILLI_TEST("整数は全文字を読めたときだけ返す") {
	LAPILLI_CHECK(parse_integer<int>("17330") == 17330);
	LAPILLI_CHECK(parse_integer<int>("007") == 7);
	LAPILLI_CHECK(parse_integer<int>("-5") == -5);
	LAPILLI_CHECK(parse_integer<unsigned long>("ff", 16) == 255UL);
	for (const char* text : {"", " 1", "1 ", "+1", "0x10", "12a", "1.5", "-"}) LAPILLI_CHECK(parse_integer<int>(text) == std::nullopt);
	LAPILLI_CHECK(parse_integer<std::uint8_t>("256") == std::nullopt);
	LAPILLI_CHECK(parse_integer<unsigned>("-1") == std::nullopt);
	LAPILLI_CHECK_EQ(require_integer<int>("42"), 42);
	bool refused = false;
	try {
		static_cast<void>(require_integer<int>("99999999999"));
	} catch (const std::out_of_range&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("小数を含む数は Number(text) の読み方で、空と数でない物は返さない") {
	LAPILLI_CHECK(parse_number("0.25") == 0.25);
	LAPILLI_CHECK(parse_number(" 12 ") == 12.0);
	LAPILLI_CHECK(parse_number("-3.5e2") == -350.0);
	for (const char* text : {"", "  ", "1.2.3", "5abc", "nan", "Infinity", "Wed, 21 Oct 2026 07:28:00 GMT"}) LAPILLI_CHECK(parse_number(text) == std::nullopt);
}
