#include "ana/contract/cbor.hpp"
#include "ana/wire/envelope.hpp"
#include "ana/wire/frame.hpp"
#include "wire_config.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <random>

using namespace concordia::ana;
using namespace concordia::ana::wire;
using concordia::ana::test::wire_config;

namespace {

constexpr std::uint32_t kMax = 4096;

std::string raw(std::string text) {
	std::erase(text, ' ');
	return lapilli::crypto::from_hex(text).value();
}
//1 つのフレームか、違反の名前か、"まだ"
std::string outcome(std::string_view bytes, std::uint32_t max = kMax) {
	FrameReader reader(max);
	reader.push(bytes);
	const auto frame = reader.next();
	if (!frame) return std::string(name_of(frame.error()));
	return *frame ? std::string(name_of((*frame)->kind)) : "まだ";
}

//service-transport.md の「例」
const std::string kRequestExample = raw("00000020 01 00000007 0101 0001 0003 535643 0000 a1 69 70726f6a6563744964 64 64656d6f");
const std::string kErrorExample = raw("00000015 03 00000007 0001 00 000a 62616420706172616d73 80");

} // namespace

LAPILLI_TEST("the 36-byte request of the document reads and writes") {
	LAPILLI_CHECK_EQ(kRequestExample.size(), std::size_t{36});
	const auto params = cbor::encode(Json{{"projectId", "demo"}});
	const auto body = encode_request({0x0101, 1, "SVC", "", *params});
	LAPILLI_CHECK(encode_frame({FrameKind::request, 7, *body}, kMax).value() == kRequestExample);

	FrameReader reader(kMax);
	reader.push(kRequestExample);
	const auto frame = reader.next();
	LAPILLI_CHECK(frame && *frame);
	LAPILLI_CHECK((*frame)->kind == FrameKind::request);
	LAPILLI_CHECK_EQ((*frame)->request_id, 7u);
	const auto request = decode_request((*frame)->body);
	LAPILLI_CHECK_EQ(request->operation, 0x0101);
	LAPILLI_CHECK_EQ(request->contract_version, 1);
	LAPILLI_CHECK_EQ(request->service_auth, std::string("SVC"));
	LAPILLI_CHECK(request->subject_auth.empty());
	LAPILLI_CHECK_EQ(decode_map(request->params, kMax)->at("projectId").get<std::string>(), std::string("demo"));
}

LAPILLI_TEST("the 25-byte error of the document reads and writes") {
	LAPILLI_CHECK_EQ(kErrorExample.size(), std::size_t{25});
	const auto body = encode_error({0x0001, false, "bad params", *encode_diagnostics({})});
	LAPILLI_CHECK(encode_frame({FrameKind::error, 7, *body}, kMax).value() == kErrorExample);
	const auto error = decode_error(std::string_view(kErrorExample).substr(9));
	LAPILLI_CHECK_EQ(error->code, 0x0001);
	LAPILLI_CHECK(!error->retryable);
	LAPILLI_CHECK_EQ(error->message, std::string("bad params"));
	LAPILLI_CHECK(decode_diagnostics(error->diagnostics, kMax)->empty());
}

LAPILLI_TEST("only the lowest flag bit is read") {
	auto body = kErrorExample.substr(9);
	body[2] = '\xfe';
	LAPILLI_CHECK(!decode_error(body)->retryable);
	body[2] = '\xff';
	LAPILLI_CHECK(decode_error(body)->retryable);
	LAPILLI_CHECK_EQ(static_cast<int>(encode_error({1, true, "", ""})->at(2)), 1);
}

LAPILLI_TEST("violations are known before the body arrives") {
	LAPILLI_CHECK_EQ(outcome(raw("00000004")), std::string("length が 5 未満"));
	LAPILLI_CHECK_EQ(outcome(raw("00000000")), std::string("length が 5 未満"));
	LAPILLI_CHECK_EQ(outcome(raw("00001001")), std::string("length が上限を超える"));
	LAPILLI_CHECK_EQ(outcome(raw("ffffffff")), std::string("length が上限を超える"));
	LAPILLI_CHECK_EQ(outcome(raw("00001000 01")), std::string("まだ"));
	LAPILLI_CHECK_EQ(outcome(raw("00000020 00")), std::string("未知の kind"));
	LAPILLI_CHECK_EQ(outcome(raw("00000020 06")), std::string("未知の kind"));
	LAPILLI_CHECK_EQ(outcome(raw("00000006 04")), std::string("ping / pong に body がある"));
	LAPILLI_CHECK_EQ(outcome(raw("00000005 04 00000001")), std::string("ping"));
}

LAPILLI_TEST("frames come out whole however the bytes are cut") {
	const std::string stream = kRequestExample + raw("00000005 05 00000009") + kErrorExample;
	for (std::size_t step = 1; step <= stream.size(); ++step) {
		FrameReader reader(kMax);
		std::string kinds;
		std::string again;
		for (std::size_t at = 0; at < stream.size(); at += step) {
			reader.push(std::string_view(stream).substr(at, step));
			while (const auto frame = reader.next().value()) {
				kinds += std::string(name_of(frame->kind)) + " ";
				again += encode_frame(*frame, kMax).value();
			}
		}
		LAPILLI_CHECK_EQ(kinds, std::string("request pong error "));
		LAPILLI_CHECK(again == stream);
	}
}

LAPILLI_TEST("lengths that exceed the rest are refused") {
	LAPILLI_CHECK(!decode_request(""));
	LAPILLI_CHECK(!decode_request(raw("0101 00")));
	LAPILLI_CHECK(!decode_request(raw("0101 0001 0004 535643")));
	LAPILLI_CHECK(!decode_request(raw("0101 0001 0003 535643 00")));
	LAPILLI_CHECK(!decode_request(raw("0101 0001 0003 535643 0001")));
	LAPILLI_CHECK(decode_request(raw("0101 0001 0000 0000")).has_value());
	LAPILLI_CHECK(!decode_error(raw("0001")));
	LAPILLI_CHECK(!decode_error(raw("0001 00 0002 41")));
	LAPILLI_CHECK(!decode_error(raw("0000 00 0000 80")));
	LAPILLI_CHECK(!decode_error(raw("0001 00 0001 ff 80")));
}

LAPILLI_TEST("what does not fit is not written") {
	const std::string secret(65536, 's');
	const auto refused = encode_request({1, 1, secret, "", ""});
	LAPILLI_CHECK(!refused);
	LAPILLI_CHECK(!refused.error().text().contains("ss"));
	LAPILLI_CHECK(!encode_request({1, 1, "a", secret, ""}));
	LAPILLI_CHECK(encode_request({1, 1, std::string(65535, 's'), "", ""}).has_value());
	LAPILLI_CHECK(encode_frame({FrameKind::response, 1, std::string(kMax - 5, 'x')}, kMax).has_value());
	LAPILLI_CHECK(!encode_frame({FrameKind::response, 1, std::string(kMax - 4, 'x')}, kMax));
}

LAPILLI_TEST("the dump names the numbers and hides the values") {
	const auto registry = parse_registry(wire_config()).value();
	const auto body = encode_request({0x7f02, 1, "SERVICE-SECRET", "PERSON-SECRET", *cbor::encode(Json{{"note", "PRIVATE"}})});
	const auto line = dump({FrameKind::request, 3, *body}, registry);
	LAPILLI_CHECK(line.contains("Execute") && line.contains("#3") && line.contains("(14 bytes)"));
	LAPILLI_CHECK(!line.contains("SECRET") && !line.contains("PRIVATE"));
	const auto error = dump({FrameKind::error, 3, *encode_error({0x7f02, true, "SERVICE-SECRET", "\x80"})}, registry);
	LAPILLI_CHECK(error.contains("UNAUTHENTICATED") && error.contains("retryable") && !error.contains("SECRET"));
	LAPILLI_CHECK(dump({FrameKind::error, 3, *encode_error({0x7fff, false, "", "\x80"})}, registry).contains("未割り当て"));
	LAPILLI_CHECK(dump({FrameKind::request, 3, "x"}, registry).contains("配置違反"));
	LAPILLI_CHECK_EQ(dump({FrameKind::ping, 9, {}}, registry), std::string("ping #9"));
}

LAPILLI_TEST("the reply envelope keeps the trace and refuses loose shapes") {
	TraceCall seen{.call = "c1", .parent_call = std::nullopt, .from = "conflux", .to = "cernere", .operation = "checkSubject", .subject = std::nullopt, .resource = std::nullopt,
		.observed = true, .error = false, .code = std::nullopt, .summary = "valid", .ref = std::nullopt, .redacted = false};
	TraceCall unseen = seen;
	unseen.call = "c2";
	unseen.parent_call = "c1";
	unseen.observed = false;
	//番号を持たない error の行は、非開示の形で出る
	TraceCall failed = seen;
	failed.call = "c3";
	failed.error = true;
	TraceCall coded = failed;
	coded.call = "c4";
	coded.code = 0x7f02;
	const auto bytes = encode_reply({Json{{"a", 1}}, "in-progress", {seen, unseen, failed, coded}});
	const auto reply = decode_reply(*bytes, kMax);
	LAPILLI_CHECK(reply.has_value());
	LAPILLI_CHECK_EQ(reply->chain_state, std::string("in-progress"));
	LAPILLI_CHECK_EQ(reply->trace.size(), std::size_t{4});
	LAPILLI_CHECK(reply->trace[3].error && reply->trace[3].code == 0x7f02);
	LAPILLI_CHECK_EQ(reply->trace[0].summary, std::string("valid"));
	LAPILLI_CHECK(!reply->trace[1].observed && reply->trace[1].parent_call == "c1");
	LAPILLI_CHECK(reply->trace[2].redacted && reply->trace[2].observed && reply->trace[2].to.empty());

	const auto refused = [](const Json& value) { return !decode_reply(*cbor::encode(value), kMax).has_value(); };
	const Json good{{"data", Json::object()}, {"chainState", "complete"}, {"trace", Json::array()}};
	LAPILLI_CHECK(!refused(good));
	for (const char* key : {"data", "chainState", "trace"}) {
		auto missing = good;
		missing.erase(key);
		LAPILLI_CHECK(refused(missing));
	}
	auto odd = good;
	odd["chainState"] = "done";
	LAPILLI_CHECK(refused(odd));
	odd = good;
	odd["extra"] = 1;
	LAPILLI_CHECK(refused(odd));
	odd = good;
	odd["trace"] = {{{"call", "c1"}, {"from", "a"}, {"to", "b"}, {"req", {{"operation", "Execute"}}}, {"res", {{"observed", false}, {"summary", "x"}}}}};
	LAPILLI_CHECK(refused(odd));
	odd["trace"] = {{{"call", "c1"}, {"from", "a"}, {"to", "b"}, {"req", {{"operation", "Execute"}}}, {"res", {{"observed", true}, {"kind", "error"}, {"summary", "x"}}}}};
	LAPILLI_CHECK(refused(odd));
	odd["trace"][0]["res"]["code"] = 5;
	LAPILLI_CHECK(!refused(odd));
	LAPILLI_CHECK(!decode_diagnostics(*cbor::encode(Json::object()), kMax));
	LAPILLI_CHECK_EQ(decode_diagnostics(*encode_diagnostics({seen}), kMax)->size(), std::size_t{1});
}

LAPILLI_TEST("mutated input never throws and never yields an oversized frame") {
	std::mt19937 engine(20261224);
	const auto random = [&engine] { return static_cast<unsigned>(engine()); };
	const std::string seed = kRequestExample + kErrorExample + raw("00000005 04 00000001");
	for (int round = 0; round < 20000; ++round) {
		std::string bytes = seed;
		for (unsigned n = random() % 6; n > 0; --n) bytes[random() % bytes.size()] = static_cast<char>(random() & 0xFFu);
		bytes.resize(random() % (bytes.size() + 1));
		FrameReader reader(64);
		reader.push(bytes);
		for (auto frame = reader.next(); frame && *frame; frame = reader.next()) {
			LAPILLI_CHECK((*frame)->body.size() <= 59);
			if (const auto request = decode_request((*frame)->body)) (void)decode_map(request->params, 64);
			if (const auto error = decode_error((*frame)->body)) (void)decode_diagnostics(error->diagnostics, 64);
			(void)decode_reply((*frame)->body, 64);
		}
	}
}
