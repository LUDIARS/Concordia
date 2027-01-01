// Domain: federation-join
// 公開の入り口の、外の相手の見分け方と、相手ごとの回数 (federation/entrance.hpp)。
#include "federation/entrance.hpp"

#include <lapilli/test/check.hpp>

#include <vector>

using namespace concordia;
using lapilli::http::Headers;

namespace {
std::string caller(const Headers& headers, const std::string& peer = "127.0.0.1") { return federation::entrance_caller(peer, headers).value_or("(refused)"); }
std::string from(const std::string& address) { return caller({{"CF-Connecting-IP", address}}); }
} // namespace

LAPILLI_TEST("外の相手は、127.0.0.1 から来た要求の cf-connecting-ip から読む") {
	LAPILLI_CHECK_EQ(from("203.0.113.9"), "203.0.113.9");
	LAPILLI_CHECK_EQ(from("::ffff:203.0.113.9"), "203.0.113.9");
	LAPILLI_CHECK_EQ(caller({{"cf-connecting-ip", "203.0.113.9"}}, "::1"), "203.0.113.9");
	for (const char* peer : {"10.0.0.9", "100.64.0.1", "203.0.113.9", ""}) LAPILLI_CHECK_EQ(caller({{"cf-connecting-ip", "203.0.113.9"}}, peer), "(refused)");
	//IPv6 は /64 でまとめる
	LAPILLI_CHECK_EQ(from("2001:db8:1:2::9"), from("2001:db8:1:2:aaaa::1"));
	LAPILLI_CHECK(from("2001:db8:1:3::9") != from("2001:db8:1:2::9"));
	LAPILLI_CHECK(from("2001:db8:1:2::9") != "(refused)");
}

LAPILLI_TEST("相手の分からない要求は受けない。ほかの見出しは読まない") {
	LAPILLI_CHECK_EQ(caller({}), "(refused)");
	LAPILLI_CHECK_EQ(caller({{"x-forwarded-for", "203.0.113.9"}, {"x-real-ip", "203.0.113.9"}}), "(refused)");
	LAPILLI_CHECK_EQ(caller({{"cf-connecting-ip", "203.0.113.9"}, {"CF-Connecting-IP", "203.0.113.9"}}), "(refused)");
	for (const char* address : {"", " ", "nobody", "203.0.113", "203.0.113.9:443", "203.0.113.9, 198.51.100.7", "0.0.0.0", "::"}) LAPILLI_CHECK_EQ(from(address), "(refused)");
}

LAPILLI_TEST("相手ごとの回数: 戻る速さと、覚えておく人数の上限") {
	federation::CallerLimits limits(2, 1, 3);
	LAPILLI_CHECK_EQ(limits.take("a", 1000), 0);
	LAPILLI_CHECK_EQ(limits.take("a", 1000), 0);
	LAPILLI_CHECK_EQ(limits.take("a", 1500), 500);
	LAPILLI_CHECK_EQ(limits.take("b", 1500), 0);
	LAPILLI_CHECK_EQ(limits.take("a", 2000), 0);
	//4 人目が来たら、いちばん長く来ていない b を忘れる。続けている a は忘れない
	LAPILLI_CHECK_EQ(limits.take("c", 2000), 0);
	LAPILLI_CHECK_EQ(limits.take("d", 2000), 0);
	LAPILLI_CHECK(limits.take("a", 2000) > 0);
}
