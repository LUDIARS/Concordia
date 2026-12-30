// Domain: ana-engine
// TLS の口: つなぐ相手の確かめ・5 つの操作・知らせ
#include "wire_station.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace concordia::ana::test::station;
using namespace concordia::ana::wire;
using namespace std::chrono_literals;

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
