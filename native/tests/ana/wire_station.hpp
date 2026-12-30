// Domain: ana-engine
// TLS の口のテストで共に使う受け口・証明書・要求の作り方 (wire_tls・wire_calls・wire_limits)
#pragma once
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

namespace concordia::ana::test::station {

using namespace concordia::ana::wire;
using namespace std::chrono_literals;

inline const std::string kServiceSecret = "SECRET-service-credential";
inline const std::string kPersonSecret = "SECRET-person-proof";

inline const TlsIdentity kCc = make_identity("concordia");
inline const TlsIdentity kProvider = make_identity("conflux");
inline const TlsIdentity kOther = make_identity("other");
inline const TlsIdentity kStranger = make_identity("stranger");
inline const TlsIdentity kExpired = make_identity("expired", -3600);

inline const Registry& registry() {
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
inline bool same(const Json& a, const Json& b) { return cbor::encode(a).value() == cbor::encode(b).value(); }

inline Replied<Json> echo(const Json& params) { return {params, "complete", {}}; }

inline std::shared_ptr<TlsClient> dial_wire(std::uint16_t port, const std::function<void(TlsClientOptions&)>& change = {}) {
	TlsClientOptions options;
	options.host = "127.0.0.1";
	options.port = port;
	options.identity = kCc;
	options.peer_keys = {key_of(kProvider)};
	options.registry = registry();
	if (change) change(options);
	return std::shared_ptr<TlsClient>(TlsClient::create(std::move(options)).value());
}
inline WireProvider provider(std::shared_ptr<TlsClient> client, std::chrono::milliseconds wait = 5s) {
	return WireProvider({.registry = registry(), .service_auth = [](Operation) { return kServiceSecret; }, .wait = wait, .durable_ledger = true}, std::move(client));
}

inline DescribeRequest describe_request() { return {{"org", "demo", "q1", "c1", std::nullopt}, "conflux", std::nullopt}; }
inline Json describe_data() { return Json{{"catalog", {{"service", "conflux"}}}, {"declRev", std::string(64, 'a')}}; }

inline std::string request_body(Operation operation, const std::string& params = "\xa0", const std::string& service = kServiceSecret, const std::string& subject = "") {
	return encode_request({registry().number_of(operation).value(), 1, service, subject, params}).value();
}
inline Frame request(std::uint32_t id, std::string body) { return {FrameKind::request, id, std::move(body)}; }
inline std::string success(const Json& data) { return encode_reply({data, "complete", {}}).value(); }

//応答の種別と番号の名前
inline std::string outcome(const std::optional<Frame>& frame) {
	if (!frame) return "closed";
	if (frame->kind != FrameKind::error) return std::string(name_of(frame->kind));
	const auto error = decode_error(frame->body);
	if (!error) return "broken error";
	const auto code = registry().error_of(error->code);
	return std::string(code ? concordia::ana::name_of(*code) : "?");
}
inline std::string ask(RawPeer& peer, std::uint32_t id, std::string body) {
	peer.send(request(id, std::move(body)));
	const auto frame = peer.receive();
	if (frame && frame->request_id != id) return "wrong id";
	return outcome(frame);
}

} // namespace concordia::ana::test::station
