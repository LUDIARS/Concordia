// Domain: ana-engine
// TLS の口: 壊れた答え・失敗の番号・生きている確かめ・上限・止め方
#include "wire_station.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace concordia::ana::test::station;
using namespace concordia::ana::wire;
using namespace std::chrono_literals;

LAPILLI_TEST("answers that break the layout or the contract cut the connection") {
	auto wrong_data = describe_data();
	wrong_data["extra"] = 1;
	using namespace std::string_literals;
	const std::vector<Frame> broken{
		{FrameKind::response, 1, "\xff"},
		{FrameKind::response, 1, success(describe_data()) + "x"},
		{FrameKind::response, 1, cbor::encode(describe_data()).value()},	//外側が無い
		{FrameKind::response, 1, success(wrong_data)},
		{FrameKind::error, 1, "\x7f\x02"},
		{FrameKind::error, 1, "\x7f\x02\x00\x00\x00"s},	//diagnostics が無い
		{FrameKind::error, 1, "\x00\x00\x00\x00\x00\x80"s},
		{FrameKind::response, 9, success(describe_data())},	//出していない requestId
		{FrameKind::request, 1, "\xa0"},
	};
	for (const auto& frame : broken) {
		RawServer server({.identity = &kProvider});
		bool cut = false;
		std::thread serving([&] {
			const auto peer = server.accept();
			(void)peer->receive();
			peer->send(frame);
			cut = !peer->receive();
		});
		const auto client = dial_wire(server.port());
		const auto reply = provider(client).describe(describe_request(), {});
		serving.join();
		LAPILLI_CHECK(cut);
		LAPILLI_CHECK(!reply && reply.error().kind == CallFailure::Kind::unreachable);
	}
}

LAPILLI_TEST("errors are refusals, and unknown numbers are never a success") {
	Station station;
	station.handle(Operation::describe, [](const Json&) -> CallResult<Json> {
		TraceCall call{.call = "c1", .parent_call = std::nullopt, .from = "concordia", .to = "conflux", .operation = "Describe", .subject = std::nullopt, .resource = std::nullopt,
			.observed = true, .error = false, .code = std::nullopt, .summary = "checked", .ref = std::nullopt, .redacted = false};
		return std::unexpected(CallFailure{CallFailure::Kind::refused, ErrorCode::not_ready, true, "later", {call}});
	});
	const auto refused = provider(dial_wire(station.open())).describe(describe_request(), {});
	LAPILLI_CHECK(!refused);
	LAPILLI_CHECK(refused.error().kind == CallFailure::Kind::refused);
	LAPILLI_CHECK(refused.error().code == ErrorCode::not_ready);
	LAPILLI_CHECK(refused.error().retryable);
	LAPILLI_CHECK_EQ(refused.error().message, std::string("NOT_READY: later"));
	LAPILLI_CHECK_EQ(refused.error().trace.size(), std::size_t{1});

	RawServer server({.identity = &kProvider});
	std::thread serving([&server] {
		const auto peer = server.accept();
		(void)peer->receive();
		//最下位でない flag も立てる
		auto body = encode_error({0x7fee, true, "you sent " + kServiceSecret, "\x80"}).value();
		body[2] = '\xff';
		peer->send(Frame{FrameKind::error, 1, body});
		(void)peer->receive();
	});
	{
		const auto unknown = provider(dial_wire(server.port())).describe(describe_request(), {});
		LAPILLI_CHECK(!unknown && unknown.error().kind == CallFailure::Kind::refused);
		LAPILLI_CHECK(unknown.error().code == ErrorCode::unavailable);
		LAPILLI_CHECK(unknown.error().retryable);
		LAPILLI_CHECK(unknown.error().message.contains("0x7fee"));
		LAPILLI_CHECK(!unknown.error().message.contains("SECRET"));
	}
	serving.join();
}

LAPILLI_TEST("nothing leaves without a number, a credential and the same version") {
	Station station;
	station.handle(Operation::describe, [](const Json&) -> CallResult<Json> { return Replied<Json>{describe_data(), "complete", {}}; });
	const auto client = dial_wire(station.open());
	const auto stopped = [](const auto& reply) {
		return !reply && reply.error().kind == CallFailure::Kind::unreachable && reply.error().message.starts_with("送っていない") && !reply.error().message.contains("SECRET");
	};
	WireProviderOptions options{.registry = registry(), .service_auth = [](Operation) { return kServiceSecret; }};

	auto unassigned = options;
	unassigned.registry.operations.erase(Operation::describe);
	LAPILLI_CHECK(stopped(WireProvider(unassigned, client).describe(describe_request(), {})));
	auto empty = options;
	empty.service_auth = [](Operation) { return std::string(); };
	LAPILLI_CHECK(stopped(WireProvider(empty, client).describe(describe_request(), {})));
	auto throwing = options;
	throwing.service_auth = [](Operation) -> std::string { throw std::runtime_error(kServiceSecret); };
	LAPILLI_CHECK(stopped(WireProvider(throwing, client).describe(describe_request(), {})));
	auto oversized = options;
	oversized.service_auth = [](Operation) { return kServiceSecret + std::string(70000, 'x'); };
	LAPILLI_CHECK(stopped(WireProvider(oversized, client).describe(describe_request(), {})));
	LAPILLI_CHECK(stopped(WireProvider(options, client).describe(describe_request(), {.subject_proof = ""})));
	auto execute = parse_execute_request(fixture("messages")["execute"]).value();
	execute.target.pin.contract_version = 2;
	LAPILLI_CHECK(stopped(WireProvider(options, client).execute(execute, {})));
	LAPILLI_CHECK_EQ(station.verified.load(), 0);
	LAPILLI_CHECK(WireProvider(options, client).describe(describe_request(), {}).has_value());
}

LAPILLI_TEST("a missing pong closes the connection and the next call makes a new one") {
	RawServer server({.identity = &kProvider});
	std::thread serving([&server] {
		for (int round = 0; round < 2; ++round) {
			const auto peer = server.accept();
			const auto frame = peer->receive();
			peer->send(Frame{FrameKind::response, frame->request_id, success(describe_data())});
			const auto ping = peer->receive();
			LAPILLI_CHECK(ping && ping->kind == FrameKind::ping);
			//別の番号の pong は答えにならない
			peer->send(Frame{FrameKind::pong, ping->request_id + 100, {}});
			LAPILLI_CHECK(!peer->receive());
		}
	});
	auto cc = provider(dial_wire(server.port(), [](TlsClientOptions& options) {
		options.ping_interval = 100ms;
		options.pong_timeout = 100ms;
	}));
	LAPILLI_CHECK(cc.describe(describe_request(), {}).has_value());
	std::this_thread::sleep_for(500ms);
	LAPILLI_CHECK(cc.describe(describe_request(), {}).has_value());
	serving.join();
}

LAPILLI_TEST("an idle connection is kept alive by pings") {
	Station station;
	std::atomic<int> closed = 0;
	station.options.log = [&closed](const std::string&) { closed += 1; };
	station.options.ping_interval = 50ms;
	station.options.pong_timeout = 2s;
	station.handle(Operation::describe, [](const Json&) -> CallResult<Json> { return Replied<Json>{describe_data(), "complete", {}}; });
	auto cc = provider(dial_wire(station.open(), [](TlsClientOptions& options) { options.ping_interval = 70ms; }));
	LAPILLI_CHECK(cc.describe(describe_request(), {}).has_value());
	std::this_thread::sleep_for(500ms);
	LAPILLI_CHECK(cc.describe(describe_request(), {}).has_value());
	LAPILLI_CHECK_EQ(closed.load(), 0);
}

LAPILLI_TEST("requests over the limit are busy and slow ones are answered once") {
	Station station;
	station.options.max_in_flight = 1;
	station.options.answer_timeout = 200ms;
	std::promise<void> release;
	station.handle(Operation::describe, [waiting = release.get_future().share()](const Json& params) -> CallResult<Json> {
		waiting.wait();
		return echo(params);
	});
	const auto peer = connect({.identity = &kCc}, station.open());
	peer->send(request(1, request_body(Operation::describe)));
	LAPILLI_CHECK_EQ(ask(*peer, 2, request_body(Operation::describe)), std::string("BUSY"));
	const auto slow = peer->receive();
	LAPILLI_CHECK_EQ(slow->request_id, 1u);
	LAPILLI_CHECK_EQ(outcome(slow), std::string("UNAVAILABLE"));
	LAPILLI_CHECK(decode_error(slow->body)->retryable);
	//終わっていない処理は枠を使ったまま
	LAPILLI_CHECK_EQ(ask(*peer, 3, request_body(Operation::describe)), std::string("BUSY"));
	release.set_value();
	//後から出た結果は返らず、次に来るのは pong
	LAPILLI_CHECK(peer->alive());
	for (std::uint32_t id = 4; station.handled < 2; ++id) LAPILLI_CHECK(ask(*peer, id, request_body(Operation::describe)) != "closed");
}

LAPILLI_TEST("connections over the limit are dropped") {
	Station station;
	station.options.max_connections = 1;
	station.handle(Operation::describe, echo);
	const auto port = station.open();
	const auto first = connect({.identity = &kCc}, port);
	LAPILLI_CHECK(first->alive());
	LAPILLI_CHECK(!connect({.identity = &kCc}, port));
	LAPILLI_CHECK(first->alive());
}

LAPILLI_TEST("an error without a number closes instead of borrowing another") {
	Station station;
	station.options.registry.errors.erase(ErrorCode::gone);
	station.handle(Operation::describe, [](const Json&) -> CallResult<Json> { return std::unexpected(CallFailure{CallFailure::Kind::refused, ErrorCode::gone, false, "", {}}); });
	const auto peer = connect({.identity = &kCc}, station.open());
	LAPILLI_CHECK_EQ(ask(*peer, 1, request_body(Operation::describe)), std::string("closed"));
}

LAPILLI_TEST("a reply that cannot be sent and a throwing handler are unavailable") {
	Station station;
	station.handle(Operation::describe, [](const Json&) -> CallResult<Json> { return Replied<Json>{Json{{"x", std::string(70000, 'x')}}, "complete", {}}; });
	station.handle(Operation::execute, [](const Json&) -> CallResult<Json> { throw std::runtime_error(kPersonSecret); });
	const auto peer = connect({.identity = &kCc}, station.open());
	LAPILLI_CHECK_EQ(ask(*peer, 1, request_body(Operation::describe)), std::string("UNAVAILABLE"));
	LAPILLI_CHECK_EQ(ask(*peer, 2, request_body(Operation::execute)), std::string("UNAVAILABLE"));
	station.server->stop();
	LAPILLI_CHECK(!station.text().contains("SECRET"));
}

LAPILLI_TEST("the server does not open without what it needs") {
	const auto refused = [](const std::function<void(TlsServerOptions&)>& change) {
		Station station;
		change(station.options);
		station.handle(Operation::describe, echo);
		return !TlsServer::start(station.options, [](const Credentials&) { return std::nullopt; }, station.handlers);
	};
	LAPILLI_CHECK(!refused([](TlsServerOptions&) {}));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.registry.operations.erase(Operation::describe); }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.registry.errors.erase(ErrorCode::unauthenticated); }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.peers.clear(); }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.peers = {{"not-a-hash", "concordia"}}; }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.address = "not an address"; }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.identity.private_key_pem = kStranger.private_key_pem; }));
	LAPILLI_CHECK(refused([](TlsServerOptions& o) { o.identity = {}; }));
	TlsClientOptions options{.host = "127.0.0.1", .port = 1, .identity = kCc, .peer_keys = {}, .registry = registry()};
	LAPILLI_CHECK(!TlsClient::create(options));
}

LAPILLI_TEST("stopping settles every waiting call and can be repeated") {
	Station station;
	std::promise<void> release;
	std::latch started(2);
	station.handle(Operation::describe, [&started, waiting = release.get_future().share()](const Json& params) -> CallResult<Json> {
		started.count_down();
		waiting.wait();
		return echo(params);
	});
	const auto client = dial_wire(station.open());
	auto cc = provider(client, 30s);
	const auto waits = [&cc] { return cc.describe(describe_request(), {}).has_value(); };
	auto a = std::async(std::launch::async, waits);
	auto b = std::async(std::launch::async, waits);
	started.wait();
	std::thread twin([&client] { client->stop(); });
	client->stop();
	twin.join();
	client->stop();
	LAPILLI_CHECK(!a.get() && !b.get());
	LAPILLI_CHECK(!waits());

	release.set_value();
	std::thread server_twin([&station] { station.server->stop(); });
	station.server->stop();
	server_twin.join();
	station.server->stop();
}

LAPILLI_TEST("an absent provider is unreachable at once") {
	std::uint16_t port = 0;
	{
		Station station;
		port = station.open();
	}
	const auto began = std::chrono::steady_clock::now();
	const auto reply = provider(dial_wire(port)).describe(describe_request(), {});
	LAPILLI_CHECK(!reply && reply.error().kind == CallFailure::Kind::unreachable);
	LAPILLI_CHECK(std::chrono::steady_clock::now() - began < 4s);
}
