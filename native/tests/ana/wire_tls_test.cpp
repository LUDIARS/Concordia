// Domain: ana-engine
#include "ana/contract/cbor.hpp"
#include "ana/wire/envelope.hpp"
#include "ana/wire/tls_server.hpp"
#include "ana/wire/wire_provider.hpp"
#include "fixture.hpp"
#include "wire_peer.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <atomic>
#include <future>
#include <latch>
#include <mutex>
#include <thread>

using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace concordia::ana::wire;
using namespace std::chrono_literals;

namespace {

const std::string kServiceSecret = "SECRET-service-credential";
const std::string kPersonSecret = "SECRET-person-proof";

const TlsIdentity kCc = make_identity("concordia");
const TlsIdentity kProvider = make_identity("conflux");
const TlsIdentity kOther = make_identity("other");
const TlsIdentity kStranger = make_identity("stranger");
const TlsIdentity kExpired = make_identity("expired", -3600);

const Registry& registry() {
	static const Registry value = assigned_registry(65536);
	return value;
}

//受け口と、そこで見えたこと
struct Station {
	std::atomic<int> verified = 0;
	std::atomic<int> handled = 0;
	std::mutex mutex;
	std::string log;
	std::string last_service;
	std::optional<std::string> last_subject;
	TlsServerOptions options;
	std::map<Operation, Handler> handlers;
	std::unique_ptr<TlsServer> server;

	Station() {
		options.address = "127.0.0.1";
		options.identity = kProvider;
		options.peers = {{key_of(kCc), "concordia"}, {key_of(kOther), "other"}, {key_of(kExpired), "expired"}};
		options.registry = registry();
		options.log = [this](const std::string& line) {
			const std::lock_guard lock(mutex);
			log += line + "\n";
		};
	}
	void handle(Operation operation, std::function<CallResult<Json>(const Json&)> answer) {
		handlers[operation] = [this, answer = std::move(answer)](const VerifiedCaller& caller, const Json& params) {
			handled += 1;
			{
				const std::lock_guard lock(mutex);
				last_service = caller.service;
				last_subject = caller.subject;
			}
			return answer(params);
		};
	}
	std::uint16_t open() {
		auto started = TlsServer::start(options, [this](const Credentials& credentials) { return verify(credentials); }, handlers);
		if (!started) throw std::runtime_error(started.error().text());
		server = std::move(*started);
		return server->port();
	}
	std::optional<VerifiedCaller> verify(const Credentials& credentials) {
		verified += 1;
		if (credentials.service_auth == "throw") throw std::runtime_error(kServiceSecret);
		if (credentials.service_auth != kServiceSecret) return std::nullopt;
		VerifiedCaller caller{"concordia", std::nullopt};
		if (credentials.subject_auth == kPersonSecret) caller.subject = "person-1";
		return caller;
	}
	std::string text() {
		const std::lock_guard lock(mutex);
		return log;
	}
};

//key の並びを問わずに比べる
bool same(const Json& a, const Json& b) { return cbor::encode(a).value() == cbor::encode(b).value(); }

Replied<Json> echo(const Json& params) { return {params, "complete", {}}; }

std::shared_ptr<TlsClient> dial_wire(std::uint16_t port, const std::function<void(TlsClientOptions&)>& change = {}) {
	TlsClientOptions options;
	options.host = "127.0.0.1";
	options.port = port;
	options.identity = kCc;
	options.peer_keys = {key_of(kProvider)};
	options.registry = registry();
	if (change) change(options);
	return std::shared_ptr<TlsClient>(TlsClient::create(std::move(options)).value());
}
WireProvider provider(std::shared_ptr<TlsClient> client, std::chrono::milliseconds wait = 5s) {
	return WireProvider({.registry = registry(), .service_auth = [](Operation) { return kServiceSecret; }, .wait = wait, .durable_ledger = true}, std::move(client));
}

DescribeRequest describe_request() { return {{"org", "demo", "q1", "c1", std::nullopt}, "conflux", std::nullopt}; }
Json describe_data() { return Json{{"catalog", {{"service", "conflux"}}}, {"declRev", std::string(64, 'a')}}; }

std::string request_body(Operation operation, const std::string& params = "\xa0", const std::string& service = kServiceSecret, const std::string& subject = "") {
	return encode_request({registry().number_of(operation).value(), 1, service, subject, params}).value();
}
Frame request(std::uint32_t id, std::string body) { return {FrameKind::request, id, std::move(body)}; }
std::string success(const Json& data) { return encode_reply({data, "complete", {}}).value(); }

//応答の種別と番号の名前
std::string outcome(const std::optional<Frame>& frame) {
	if (!frame) return "closed";
	if (frame->kind != FrameKind::error) return std::string(name_of(frame->kind));
	const auto error = decode_error(frame->body);
	if (!error) return "broken error";
	const auto code = registry().error_of(error->code);
	return std::string(code ? concordia::ana::name_of(*code) : "?");
}
std::string ask(RawPeer& peer, std::uint32_t id, std::string body) {
	peer.send(request(id, std::move(body)));
	const auto frame = peer.receive();
	if (frame && frame->request_id != id) return "wrong id";
	return outcome(frame);
}

} // namespace

LAPILLI_TEST("the five operations reach the provider and come back") {
	const auto m = fixture("messages");
	Station station;
	std::map<Operation, Json> asked;
	const auto serve = [&](Operation operation, Json reply) {
		station.handle(operation, [&asked, operation, reply = std::move(reply)](const Json& params) -> CallResult<Json> {
			asked[operation] = params;
			return Replied<Json>{reply, "complete", {}};
		});
	};
	serve(Operation::describe, describe_data());
	serve(Operation::execute, m["executeReply"]);
	serve(Operation::get_status, m["getStatusReply"]);
	serve(Operation::get_result, m["getResultReply"]);
	const auto snapshot = m["getStatusReply"]["snapshot"];
	serve(Operation::cancel, Json{{"disposition", "requested"}, {"snapshot", snapshot}});
	auto cc = provider(dial_wire(station.open()));

	LAPILLI_CHECK_EQ(cc.describe(describe_request(), {})->data.decl_rev, std::string(64, 'a'));
	const auto executed = cc.execute(parse_execute_request(m["execute"]).value(), {.subject_proof = kPersonSecret});
	LAPILLI_CHECK(executed.has_value());
	LAPILLI_CHECK_EQ(executed->data.snapshot.execution, std::string("e1"));
	LAPILLI_CHECK_EQ(station.last_service, std::string("concordia"));
	LAPILLI_CHECK(station.last_subject == "person-1");
	LAPILLI_CHECK(cc.get_status(parse_get_status_request(m["getStatus"]).value(), {})->data == parse_snapshot(snapshot, "s").value());
	LAPILLI_CHECK(!station.last_subject);
	LAPILLI_CHECK(cc.get_result(parse_get_result_request(m["getResult"]).value(), {})->data.result.has_value());
	LAPILLI_CHECK(cc.cancel(parse_cancel_request(m["cancel"]).value(), {})->data.disposition == CancelDisposition::requested);
	LAPILLI_CHECK(same(asked[Operation::execute], m["execute"]));
	LAPILLI_CHECK(same(asked[Operation::cancel], m["cancel"]));
	LAPILLI_CHECK_EQ(station.verified.load(), 5);
	LAPILLI_CHECK(cc.durable_ledger());
}

LAPILLI_TEST("a provider reports events with its verified service code") {
	const auto m = fixture("messages");
	Station station;
	std::string from;
	std::string event;
	station.handlers[Operation::report_event] = report_event_handler(1, [&](const VerifiedCaller& caller, const ReportEventRequest& request) -> CallResult<ReportEventReply> {
		from = caller.service;
		event = request.event_id;
		return Replied<ReportEventReply>{parse_report_event_reply(m["reportEventReply"]).value(), "complete", {}};
	});
	const auto peer = connect({.identity = &kCc}, station.open());
	peer->send(request(7, request_body(Operation::report_event, *cbor::encode(m["reportEvent"]))));
	const auto frame = peer->receive();
	LAPILLI_CHECK_EQ(outcome(frame), std::string("response"));
	LAPILLI_CHECK(same(decode_reply(frame->body, 65536)->data, m["reportEventReply"]));
	LAPILLI_CHECK_EQ(from, std::string("concordia"));
	LAPILLI_CHECK_EQ(event, m["reportEvent"]["eventId"].get<std::string>());

	auto broken = m["reportEvent"];
	broken["kind"] = "PRIVATE";
	peer->send(request(8, request_body(Operation::report_event, *cbor::encode(broken))));
	const auto refused = peer->receive();
	LAPILLI_CHECK_EQ(outcome(refused), std::string("INVALID_ARGUMENT"));
	LAPILLI_CHECK(decode_error(refused->body)->message.contains("kind") && !refused->body.contains("PRIVATE"));
	auto other_version = m["reportEvent"];
	other_version["target"]["pin"]["contractVersion"] = 2;
	LAPILLI_CHECK_EQ(ask(*peer, 9, request_body(Operation::report_event, *cbor::encode(other_version))), std::string("INVALID_ARGUMENT"));
}

LAPILLI_TEST("the server refuses TLS 1.2, missing or unknown keys and other protocols") {
	Station station;
	station.handle(Operation::describe, echo);
	const auto port = station.open();
	const auto passes = [port](const PeerSetup& setup) {
		const auto peer = connect(setup, port);
		return peer && peer->alive();
	};
	LAPILLI_CHECK(passes({.identity = &kCc}));
	LAPILLI_CHECK(!passes({.identity = &kCc, .version = TLS1_2_VERSION}));
	LAPILLI_CHECK(!passes({.identity = nullptr}));
	LAPILLI_CHECK(!passes({.identity = &kStranger}));
	LAPILLI_CHECK(!passes({.identity = &kExpired}));
	LAPILLI_CHECK(!passes({.identity = &kCc, .alpn = "http/1.1"}));
	LAPILLI_CHECK(!passes({.identity = &kCc, .alpn = "ludiars-service/10"}));
	LAPILLI_CHECK(!passes({.identity = &kCc, .alpn = ""}));

	//handshake と同時に送った要求も読まれない
	const auto peer = connect({.identity = &kStranger}, port);
	if (peer) LAPILLI_CHECK_EQ(ask(*peer, 1, request_body(Operation::describe)), std::string("closed"));
	LAPILLI_CHECK_EQ(station.verified.load(), 0);
}

LAPILLI_TEST("the client refuses TLS 1.2, unknown keys and other protocols") {
	const auto attempt = [](const PeerSetup& setup) {
		RawServer server(setup);
		std::thread accepting([&server] {
			//拒まれた接続には要求が一つも来ない
			if (const auto peer = server.accept()) LAPILLI_CHECK(!peer->receive());
		});
		auto cc = provider(dial_wire(server.port()));
		const auto reply = cc.describe(describe_request(), {.subject_proof = kPersonSecret});
		accepting.join();
		return !reply && reply.error().kind == CallFailure::Kind::unreachable;
	};
	LAPILLI_CHECK(attempt({.identity = &kProvider, .version = TLS1_2_VERSION}));
	LAPILLI_CHECK(attempt({.identity = &kStranger}));
	LAPILLI_CHECK(attempt({.identity = &kProvider, .alpn = "http/1.1"}));
	LAPILLI_CHECK(attempt({.identity = &kProvider, .alpn = ""}));
}

LAPILLI_TEST("early data is not accepted and no session can be resumed") {
	Station station;
	station.handle(Operation::describe, echo);
	const auto port = station.open();
	const auto peer = connect({.identity = &kCc}, port);
	LAPILLI_CHECK(peer->alive());
	const Held<SSL_SESSION> session(SSL_get1_session(peer->ssl()));
	LAPILLI_CHECK_EQ(SSL_SESSION_is_resumable(session.get()), 0);

	//勝手に作った PSK で early data を送りつける
	const auto context = client_context({.identity = &kCc});
	SSL_CTX_set_psk_use_session_callback(context.get(), [](SSL* ssl, const EVP_MD*, const unsigned char** id, size_t* id_size, SSL_SESSION** out) {
		static const unsigned char kName[] = {'x'};
		static const unsigned char kKey[32] = {1};
		static const unsigned char kAlpn[] = {'l', 'u', 'd', 'i', 'a', 'r', 's', '-', 's', 'e', 'r', 'v', 'i', 'c', 'e', '/', '1'};
		static const unsigned char kAes128GcmSha256[] = {0x13, 0x01};
		SSL_SESSION* made = SSL_SESSION_new();
		SSL_SESSION_set1_master_key(made, kKey, sizeof(kKey));
		SSL_SESSION_set_cipher(made, SSL_CIPHER_find(ssl, kAes128GcmSha256));
		SSL_SESSION_set_protocol_version(made, TLS1_3_VERSION);
		SSL_SESSION_set_max_early_data(made, 1024);
		SSL_SESSION_set1_alpn_selected(made, kAlpn, sizeof(kAlpn));
		*id = kName;
		*id_size = sizeof(kName);
		*out = made;
		return 1;
	});
	auto ssl = dial(context.get(), port);
	const auto early = encode_frame(request(1, request_body(Operation::describe)), 65536).value();
	std::size_t written = 0;
	LAPILLI_CHECK_EQ(SSL_write_early_data(ssl.get(), early.data(), early.size(), &written), 1);
	LAPILLI_CHECK_EQ(written, early.size());
	const bool connected = SSL_connect(ssl.get()) == 1;
	LAPILLI_CHECK(SSL_get_early_data_status(ssl.get()) != SSL_EARLY_DATA_ACCEPTED);
	if (connected) (void)RawPeer(std::move(ssl)).alive();
	LAPILLI_CHECK_EQ(station.verified.load(), 0);
}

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
