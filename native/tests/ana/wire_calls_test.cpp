// Domain: ana-engine
// TLS の口: 枠と要求の決まり・答えの順・切れた時
#include "wire_station.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace concordia::ana::test::station;
using namespace concordia::ana::wire;
using namespace std::chrono_literals;

LAPILLI_TEST("frame violations cut the connection and nothing else") {
	Station station;
	std::promise<void> release;
	station.handle(Operation::describe, [waiting = release.get_future().share()](const Json& params) -> CallResult<Json> {
		waiting.wait();
		return echo(params);
	});
	const auto port = station.open();
	const auto healthy = connect({.identity = &kCc}, port);
	LAPILLI_CHECK(healthy->alive());
	using namespace std::string_literals;
	const std::vector<std::string> violations{
		"\x00\x01\x00\x01"s,	//上限 65536 を超える
		"\x00\x00\x00\x04"s,
		"\x00\x00\x00\x05\x00"s,
		"\x00\x00\x00\x05\x06"s,
		"\x00\x00\x00\x06\x04"s,
		encode_frame({FrameKind::response, 1, "\xa0"}, 65536).value(),
		encode_frame(request(3, request_body(Operation::describe)), 65536).value() + encode_frame(request(3, request_body(Operation::describe)), 65536).value(),
	};
	for (const auto& bytes : violations) {
		const auto peer = connect({.identity = &kCc}, port);
		peer->send(bytes);
		LAPILLI_CHECK(!peer->receive());
	}
	release.set_value();
	LAPILLI_CHECK(healthy->alive());
}

LAPILLI_TEST("malformed requests are answered and the connection stays") {
	Station station;
	station.handle(Operation::describe, echo);
	const auto peer = connect({.identity = &kCc}, station.open());
	using namespace std::string_literals;
	std::uint32_t id = 0;
	for (const auto& body : {"\x7f"s, "\x7f\x01\x00\x01\x00\x09"s + "abc", "\x7f\x01\x00\x01\x00\x01"s + "a\x00\x09"s}) LAPILLI_CHECK_EQ(ask(*peer, ++id, body), std::string("TRANSPORT_MALFORMED"));
	LAPILLI_CHECK_EQ(station.verified.load(), 0);
	const std::vector<std::string> params{
		""s,	//何も無い
		"\xff"s,
		"\xa2\x61\x61\x01\x61\x61\x02"s,	//同じ key が二度
		"\xa1\x61\x61\xfb\x3f\xf0\x00\x00\x00\x00\x00\x00"s,	//浮動小数
		"\xa1\x61\x61\x41\x00"s,	//byte string
		"\xa1\x61\x61\xc1\x00"s,	//tag
		"\xa1\x61\x61\xf7"s,	//undefined
		"\xa0\x00"s,	//後ろに余り
		"\xbf\xff"s,	//不定長
		"\xa1\x61\x61\x18\x01"s,	//最短でない整数
		"\x80"s,	//map でない
	};
	for (const auto& bytes : params) LAPILLI_CHECK_EQ(ask(*peer, ++id, request_body(Operation::describe, bytes)), std::string("TRANSPORT_MALFORMED"));
	LAPILLI_CHECK_EQ(station.handled.load(), 0);
	LAPILLI_CHECK_EQ(ask(*peer, ++id, request_body(Operation::describe)), std::string("response"));
}

LAPILLI_TEST("operation and version are judged before the credential") {
	Station station;
	station.handle(Operation::describe, echo);
	const auto peer = connect({.identity = &kCc}, station.open());
	LAPILLI_CHECK_EQ(ask(*peer, 1, request_body(Operation::execute, "\xff", "")), std::string("TRANSPORT_OPERATION_UNKNOWN"));
	LAPILLI_CHECK_EQ(ask(*peer, 2, encode_request({0x0101, 1, "", "", "\xa0"}).value()), std::string("TRANSPORT_OPERATION_UNKNOWN"));
	LAPILLI_CHECK_EQ(ask(*peer, 3, encode_request({0x0301, 2, "", "", "\xff"}).value()), std::string("VERSION_UNSUPPORTED"));
	LAPILLI_CHECK_EQ(station.verified.load(), 0);
}

LAPILLI_TEST("every request is verified on its own, before its params are read") {
	Station station;
	station.handle(Operation::describe, echo);
	const auto port = station.open();
	const auto peer = connect({.identity = &kCc}, port);
	const auto describe = [](const std::string& params, const std::string& service, const std::string& subject = "") { return request_body(Operation::describe, params, service, subject); };
	LAPILLI_CHECK_EQ(ask(*peer, 1, describe("\xff", "wrong")), std::string("UNAUTHENTICATED"));
	LAPILLI_CHECK_EQ(ask(*peer, 2, describe("\xa0", kServiceSecret)), std::string("response"));
	LAPILLI_CHECK_EQ(ask(*peer, 3, describe("\xa0", "")), std::string("UNAUTHENTICATED"));
	LAPILLI_CHECK_EQ(ask(*peer, 4, describe("\xa0", "wrong")), std::string("UNAUTHENTICATED"));
	LAPILLI_CHECK_EQ(ask(*peer, 5, describe("\xa0", "throw")), std::string("UNAUTHENTICATED"));
	//確かめられない本人の証明を、人のいない要求として通さない
	LAPILLI_CHECK_EQ(ask(*peer, 6, describe("\xa0", kServiceSecret, "stale")), std::string("UNAUTHENTICATED"));
	LAPILLI_CHECK_EQ(ask(*peer, 7, describe("\xa0", kServiceSecret, kPersonSecret)), std::string("response"));
	//別のサービスの鍵でつないで、concordia の資格を出す
	const auto other = connect({.identity = &kOther}, port);
	LAPILLI_CHECK_EQ(ask(*other, 1, describe("\xa0", kServiceSecret)), std::string("UNAUTHENTICATED"));
	LAPILLI_CHECK_EQ(station.handled.load(), 2);
	station.server->stop();
	LAPILLI_CHECK(!station.text().contains("SECRET"));
}

LAPILLI_TEST("answers come back in any order on one connection") {
	Station station;
	std::latch second_done(1);
	station.handle(Operation::describe, [&](const Json& params) -> CallResult<Json> {
		if (params.at("n") == 1) second_done.wait();
		return echo(params);
	});
	const auto peer = connect({.identity = &kCc}, station.open());
	peer->send(request(1, request_body(Operation::describe, *cbor::encode(Json{{"n", 1}}))));
	peer->send(request(2, request_body(Operation::describe, *cbor::encode(Json{{"n", 2}}))));
	const auto first = peer->receive();
	LAPILLI_CHECK_EQ(first->request_id, 2u);
	LAPILLI_CHECK_EQ(decode_reply(first->body, 65536)->data.at("n").get<int>(), 2);
	second_done.count_down();
	const auto last = peer->receive();
	LAPILLI_CHECK_EQ(last->request_id, 1u);
	LAPILLI_CHECK_EQ(decode_reply(last->body, 65536)->data.at("n").get<int>(), 1);
}

LAPILLI_TEST("the client matches reversed answers to its calls") {
	RawServer server({.identity = &kProvider});
	std::thread serving([&server] {
		const auto peer = server.accept();
		std::vector<Frame> asked{*peer->receive(), *peer->receive(), *peer->receive()};
		std::ranges::reverse(asked);
		for (const auto& frame : asked) {
			auto data = describe_data();
			data["catalog"] = decode_map(decode_request(frame.body)->params, 65536).value();
			peer->send(Frame{FrameKind::response, frame.request_id, success(data)});
		}
		(void)peer->receive();
	});
	{
		auto cc = provider(dial_wire(server.port()));
		std::vector<std::future<std::string>> calls;
		for (const char* chain : {"q1", "q2", "q3"}) {
			calls.push_back(std::async(std::launch::async, [&cc, chain] {
				auto request = describe_request();
				request.ctx.chain = chain;
				return cc.describe(request, {})->data.catalog.at("ctx").at("chain").get<std::string>();
			}));
		}
		LAPILLI_CHECK_EQ(calls[0].get(), std::string("q1"));
		LAPILLI_CHECK_EQ(calls[1].get(), std::string("q2"));
		LAPILLI_CHECK_EQ(calls[2].get(), std::string("q3"));
	}
	serving.join();
}

LAPILLI_TEST("the same requestId on two connections stays apart") {
	Station station;
	std::latch second_done(1);
	station.handle(Operation::describe, [&](const Json& params) -> CallResult<Json> {
		if (params.at("n") == 1) second_done.wait();
		return echo(params);
	});
	const auto port = station.open();
	const auto a = connect({.identity = &kCc}, port);
	const auto b = connect({.identity = &kCc}, port);
	a->send(request(7, request_body(Operation::describe, *cbor::encode(Json{{"n", 1}}))));
	b->send(request(7, request_body(Operation::describe, *cbor::encode(Json{{"n", 2}}))));
	LAPILLI_CHECK_EQ(decode_reply(b->receive()->body, 65536)->data.at("n").get<int>(), 2);
	second_done.count_down();
	LAPILLI_CHECK_EQ(decode_reply(a->receive()->body, 65536)->data.at("n").get<int>(), 1);
}

LAPILLI_TEST("a cut before the answer is unreachable, and the next call connects again") {
	RawServer server({.identity = &kProvider});
	std::vector<std::string> credentials;
	std::thread serving([&] {
		for (const bool answer : {false, true}) {
			const auto peer = server.accept();
			const auto frame = peer->receive();
			credentials.push_back(decode_request(frame->body)->service_auth);
			//世代が変わると requestId は振り直される
			LAPILLI_CHECK_EQ(frame->request_id, 1u);
			if (!answer) continue;
			peer->send(Frame{FrameKind::response, frame->request_id, success(describe_data())});
			(void)peer->receive();
		}
	});
	{
		int issued = 0;
		WireProvider cc({.registry = registry(), .service_auth = [&issued](Operation) { return kServiceSecret + std::to_string(++issued); }, .wait = 5s}, dial_wire(server.port()));
		const auto cut = cc.describe(describe_request(), {.subject_proof = kPersonSecret});
		LAPILLI_CHECK(!cut && cut.error().kind == CallFailure::Kind::unreachable);
		LAPILLI_CHECK(!cut.error().message.contains("SECRET"));
		LAPILLI_CHECK(cc.describe(describe_request(), {}).has_value());
	}
	serving.join();
	//資格は要求ごとに取り直す
	const std::vector fresh{kServiceSecret + "1", kServiceSecret + "2"};
	LAPILLI_CHECK(credentials == fresh);
}

LAPILLI_TEST("an answer after the wait is dropped without disturbing the connection") {
	RawServer server({.identity = &kProvider});
	std::thread serving([&server] {
		const auto peer = server.accept();
		const auto late = peer->receive();
		const auto next = peer->receive();
		LAPILLI_CHECK_EQ(next->request_id, 2u);
		auto stale = describe_data();
		stale["declRev"] = std::string(64, 'b');
		peer->send(Frame{FrameKind::response, late->request_id, success(stale)});
		peer->send(Frame{FrameKind::response, next->request_id, success(describe_data())});
		//同じ ID への二度目の応答は違反
		const auto last = peer->receive();
		LAPILLI_CHECK_EQ(last->request_id, 3u);
		peer->send(Frame{FrameKind::response, late->request_id, success(stale)});
		LAPILLI_CHECK(!peer->receive());
	});
	const auto client = dial_wire(server.port());
	const auto timed_out = provider(client, 200ms).describe(describe_request(), {});
	LAPILLI_CHECK(!timed_out && timed_out.error().kind == CallFailure::Kind::unreachable);
	auto cc = provider(client);
	LAPILLI_CHECK_EQ(cc.describe(describe_request(), {})->data.decl_rev, std::string(64, 'a'));
	LAPILLI_CHECK(!cc.describe(describe_request(), {}));
	serving.join();
}
