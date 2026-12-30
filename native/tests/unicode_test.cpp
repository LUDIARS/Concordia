// Domain: persistence
// shared/unicode が JS の normalize("NFKC")・toLowerCase と同じか (期待値は native/parity/tools/unicode.mjs)
#include "settings_support.hpp"
#include "shared/unicode.hpp"

#include <lapilli/test/check.hpp>

LAPILLI_TEST("NFKC と小文字化は JS と同じ") {
	for (const auto& c : concordia::test::load_fixture("unicode.json")) {
		const auto text = c.at(0).get<std::string>();
		LAPILLI_CHECK(concordia::test::same(concordia::shared::nfkc(text), c.at(1), "nfkc " + text));
		if (!c.at(2).is_null()) LAPILLI_CHECK(concordia::test::same(concordia::shared::unicode_lower(text), c.at(2), "lower " + text));
	}
}

LAPILLI_TEST("空や大文字の無い文字列はそのまま") {
	LAPILLI_CHECK(concordia::shared::nfkc("") == "" && concordia::shared::unicode_lower("abc 日本語") == "abc 日本語");
}
