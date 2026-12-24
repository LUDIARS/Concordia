// Domain: ana-engine
#include "ana/contract/primitives.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana;

LAPILLI_TEST("identifiers accept only the contract grammar") {
	LAPILLI_CHECK(is_id("A0._-z"));
	LAPILLI_CHECK(!is_id(""));
	LAPILLI_CHECK(!is_id("-a"));
	LAPILLI_CHECK(!is_id(std::string(97, 'a')));
	LAPILLI_CHECK(!is_id("a/b"));
	LAPILLI_CHECK(is_name("store-busy"));
	LAPILLI_CHECK(!is_name("Store"));
	LAPILLI_CHECK(!is_name("timed_out"));
	LAPILLI_CHECK(is_subject("build.record.read"));
	LAPILLI_CHECK(!is_subject("build"));
	LAPILLI_CHECK(!is_subject("a.b.c.d.e"));
	LAPILLI_CHECK(!is_subject("a..b"));
	LAPILLI_CHECK(is_commit(std::string(40, 'a')));
	LAPILLI_CHECK(!is_commit(std::string(12, 'a')));
	LAPILLI_CHECK(!is_commit(std::string(40, 'A')));
	LAPILLI_CHECK(is_hash(std::string(64, '0')));
}

LAPILLI_TEST("versions reject leading zeros and a zero major") {
	LAPILLI_CHECK_EQ(parse_version("1.0.12")->text(), std::string("1.0.12"));
	LAPILLI_CHECK(!parse_version("0.1.0"));
	LAPILLI_CHECK(!parse_version("1.01.0"));
	LAPILLI_CHECK(!parse_version("1.0"));
	LAPILLI_CHECK(!parse_version("1.0.0.0"));
	LAPILLI_CHECK(!parse_version("1.0.65536"));
	LAPILLI_CHECK(*parse_version("1.2.0") < *parse_version("1.10.0"));
}

LAPILLI_TEST("times are UTC milliseconds that really exist") {
	LAPILLI_CHECK(parse_time("2026-12-22T10:00:00.100Z").has_value());
	LAPILLI_CHECK(!parse_time("2026-12-22T10:00:00Z"));
	LAPILLI_CHECK(!parse_time("2026-12-22T10:00:00.100+09:00"));
	LAPILLI_CHECK(!parse_time("2026-02-30T10:00:00.100Z"));
	LAPILLI_CHECK(!parse_time("2026-12-22T24:00:00.000Z"));
	LAPILLI_CHECK_EQ(format_time(*parse_time("2026-12-22T10:00:00.100Z")), std::string("2026-12-22T10:00:00.100Z"));
}

LAPILLI_TEST("text is non-empty UTF-8 without control characters") {
	LAPILLI_CHECK(is_text("対象版の記録"));
	LAPILLI_CHECK(!is_text(""));
	LAPILLI_CHECK(!is_text("a\nb"));
	LAPILLI_CHECK(!is_text("\xC0\xAF"));
	LAPILLI_CHECK(!is_text("\xED\xA0\x80"));
	LAPILLI_CHECK(!is_text(std::string(513, 'a')));
}

LAPILLI_TEST("ObjectReader keeps the first failure and refuses unknown keys and null") {
	const Json value = {{"a", 1}, {"b", nullptr}};
	ObjectReader unknown(value, "x", {"a"});
	LAPILLI_CHECK_EQ(unknown.error()->path, std::string("x.b"));
	ObjectReader reader(value, "x", {"a", "b", "c"});
	reader.id("a");
	reader.id("c");
	LAPILLI_CHECK_EQ(reader.error()->path, std::string("x.a"));
	ObjectReader null_reader(value, "x", {"a", "b"});
	LAPILLI_CHECK(!null_reader.optional_id("b"));
	LAPILLI_CHECK(!null_reader.ok());
}
