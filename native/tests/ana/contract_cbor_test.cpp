// Domain: ana-engine
#include "ana/contract/cbor.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

using namespace concordia::ana;
using lapilli::crypto::from_hex;
using lapilli::crypto::to_hex;

namespace {
std::string hex(const Json& value) { return to_hex(*cbor::encode(value)); }
bool refuses(const std::string& hex_text) { return !cbor::decode(*from_hex(hex_text)); }
}

LAPILLI_TEST("encoding is the RFC 8949 deterministic form") {
	LAPILLI_CHECK_EQ(hex(0), std::string("00"));
	LAPILLI_CHECK_EQ(hex(23), std::string("17"));
	LAPILLI_CHECK_EQ(hex(24), std::string("1818"));
	LAPILLI_CHECK_EQ(hex(1000), std::string("1903e8"));
	LAPILLI_CHECK_EQ(hex(1000000), std::string("1a000f4240"));
	LAPILLI_CHECK_EQ(hex(1000000000000), std::string("1b000000e8d4a51000"));
	LAPILLI_CHECK_EQ(hex(-1), std::string("20"));
	LAPILLI_CHECK_EQ(hex(-1000), std::string("3903e7"));
	LAPILLI_CHECK_EQ(hex("水"), std::string("63e6b0b4"));
	LAPILLI_CHECK_EQ(hex(Json::array({1, true, false})), std::string("8301f5f4"));
	//短いキーが先、同じ長さならバイト順。JSON の並びには依らない
	Json object = Json::object();
	object["bb"] = 1;
	object["c"] = 2;
	object["a"] = 3;
	LAPILLI_CHECK_EQ(hex(object), std::string("a3616103616302626262" "01"));
}

LAPILLI_TEST("values outside the contract cannot be encoded") {
	LAPILLI_CHECK(!cbor::encode(Json(nullptr)));
	LAPILLI_CHECK(!cbor::encode(Json(1.5)));
	LAPILLI_CHECK(!cbor::encode(Json(9007199254740992LL)));
	LAPILLI_CHECK(!cbor::encode(Json("\xff")));
}

LAPILLI_TEST("the decoder refuses everything the transport forbids") {
	LAPILLI_CHECK(refuses("1817"));	//最短でない整数
	LAPILLI_CHECK(refuses("1b0000000000000001"));
	LAPILLI_CHECK(refuses("9f01ff"));	//不定長
	LAPILLI_CHECK(refuses("4161"));	//byte string
	LAPILLI_CHECK(refuses("c001"));	//tag
	LAPILLI_CHECK(refuses("f6"));	//null
	LAPILLI_CHECK(refuses("f7"));	//undefined
	LAPILLI_CHECK(refuses("f93c00"));	//浮動小数
	LAPILLI_CHECK(refuses("0000"));	//末尾の余り
	LAPILLI_CHECK(refuses("a2616101616102"));	//重複キー
	LAPILLI_CHECK(refuses("a10101"));	//文字列でないキー
	LAPILLI_CHECK(refuses("61ff"));	//UTF-8 でない
	LAPILLI_CHECK(refuses("8301"));	//途中で終わる
	LAPILLI_CHECK(refuses("1b0020000000000000"));	//2^53
	LAPILLI_CHECK(refuses("9bffffffffffffffff"));	//巨大な件数
	LAPILLI_CHECK(refuses(""));
}

LAPILLI_TEST("canonical order is enforced only when asked") {
	const auto bytes = *from_hex("a2616202616101");
	LAPILLI_CHECK(cbor::decode(bytes).has_value());
	LAPILLI_CHECK(!cbor::decode(bytes, {}, true));
}

LAPILLI_TEST("depth and item limits stop hostile input") {
	std::string deep(64, '\x81');
	deep.push_back('\x01');
	LAPILLI_CHECK(!cbor::decode(deep));
	cbor::Limits limits;
	limits.max_items = 3;
	LAPILLI_CHECK(!cbor::decode(*from_hex("8401020304"), limits));
}

LAPILLI_TEST("round trip keeps the value") {
	const Json value = {{"a", Json::array({1, -5, "x"})}, {"b", {{"c", true}}}};
	const auto back = cbor::decode(*cbor::encode(value), {}, true);
	LAPILLI_CHECK(back.has_value());
	LAPILLI_CHECK_EQ(*cbor::encode(*back), *cbor::encode(value));
}
