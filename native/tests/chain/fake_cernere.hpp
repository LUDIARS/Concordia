// Domain: service-chain
// 試験の相手: Cernere のサービス間の口 (spec/interface/service-link.md) のうち、セッション・一覧・資格の発行を、本物の接続の上で答える。
// セッションは、つないだサービスごとに 1 つ持つ (Concordia と、ワーカー用 Cc など)。
// 資格は、試験のたびに作る鍵で署名した PASETO v4.public。受ける側は本物の確かめ方 (portus::ServiceTrust) で見る。
#pragma once
#include "ana/contract/primitives.hpp"
#include "chain/service_link.hpp"
#include "shared/text.hpp"
#include "throwaway_key.hpp"

#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/crypto.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

//Thread-safety: thread-safe。登録 (公開の値) は open の前に入れる
class FakeCernere {
public:
	std::string own_key = new_key();
	std::string local_name = "ce-test-" + shared::random_uuid();
	std::string client = "id:secret";	//どのサービスも同じ ID と秘密でセッションを開く
	std::optional<std::uint16_t> remote_port{};	//入れると、127.0.0.1 の wss でも受ける (別のプロセスとの試験)

	FakeCernere() = default;
	~FakeCernere() { close(); }
	FakeCernere(const FakeCernere&) = delete;
	FakeCernere& operator=(const FakeCernere&) = delete;

	//サービスの鍵を登録する。二度目は入れ替え
	void enroll(const std::string& service, const std::string& key_pem) { enroll_key(service, fingerprint(key_pem)); }
	void enroll_key(const std::string& service, const std::string& key_sha256) {
		//本物の名前 (storage_slug) の決まり
		if (service.empty() || service.size() > 50 || service.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) throw std::runtime_error("fake cernere: no such name can be registered: " + service);
		change([&] { keys_[service] = key_sha256; });
	}
	void revoke(const std::string& service) {
		change([&] { keys_.erase(service); });
	}
	//from が to を呼んでよいか
	void allow(const std::string& from, const std::string& to, bool allowed = true) {
		change([&] {
			if (allowed) pairs_.emplace(from, to);
			else pairs_.erase({from, to});
		});
	}
	//サービスに登録した権限 (資源:動作)
	void grant(const std::string& service, std::vector<std::string> scopes) {
		change([&] { scopes_[service] = std::move(scopes); });
	}
	//service が audience を呼ぶときの資格。本物は service のセッションから取る
	std::string service_token(const std::string& service, const std::string& key_pem, const std::string& audience) {
		const std::lock_guard lock(mutex_);
		return token(audience, fingerprint(key_pem), service);
	}
	//service が受け取る一覧
	portus::Json register_of(const std::string& service) {
		const std::lock_guard lock(mutex_);
		return register_for(service);
	}
	int opened() {
		const std::lock_guard lock(mutex_);
		return opened_;
	}

	void open() {
		celeritas::NodeOptions options;
		options.service = chain::kCernereService;
		options.identity = identity_of(own_key);
		options.local_name = local_name;
		if (remote_port) options.remote = celeritas::RemoteListener{.address = "127.0.0.1", .port = *remote_port};
		options.peer_check = [this](const celeritas::PeerKey& key) -> std::optional<std::string> {
			const std::lock_guard lock(mutex_);
			for (const auto& [service, registered] : keys_) {
				if (registered == key.sha256) return service;
			}
			return std::nullopt;
		};
		options.verify = [this](const celeritas::Credentials& credentials) -> std::optional<celeritas::Caller> {
			const std::lock_guard lock(mutex_);
			const bool opening = credentials.operation == std::to_underlying(portus::ServiceLinkOperation::open_session);
			const auto session = sessions_.find(credentials.connected_service);
			const auto expected = opening ? client : session == sessions_.end() ? std::string() : session->second.token;
			if (expected.empty() || credentials.service_auth != expected) return std::nullopt;
			return celeritas::Caller{.service = credentials.connected_service, .subject = {}};
		};
		const auto operation = [this](portus::ServiceLinkOperation number, auto handle) {
			return celeritas::Operation{.number = std::to_underlying(number),
				.contract_versions = {portus::kServiceLinkVersion},
				.errors = {.version_unsupported = 0x0501, .unauthenticated = 0x0502, .busy = 0x0506, .unavailable = 0x0507},
				.handle = [this, handle](celeritas::Request&& request, celeritas::Reply reply) { (this->*handle)(request, reply); },
				.runs_on = celeritas::RunsOn::Worker};
		};
		options.operations = {operation(portus::ServiceLinkOperation::open_session, &FakeCernere::open_session),
			operation(portus::ServiceLinkOperation::issue_service_auth, &FakeCernere::issue), operation(portus::ServiceLinkOperation::wait_register, &FakeCernere::wait)};
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("fake cernere: " + started.detail);
		node_ = std::move(started.node);
	}
	void close() {
		if (node_) node_->stop();
		node_.reset();
	}

private:
	template <class Act>
	void change(const Act& act) {
		const std::lock_guard lock(mutex_);
		act();
		++revision_;
		for (auto& [service, session] : sessions_) {
			if (session.waiting) session.waiting->finish(bytes(portus::Json::object({{"register", register_for(service)}})));
			session.waiting.reset();
		}
	}
	static std::string bytes(const portus::Json& value) { return portus::cbor_encode(value).bytes.value(); }

	portus::Json register_for(const std::string& service) const {
		portus::Json::Array peers;
		for (const auto& [other, key] : keys_) {
			const bool inbound = pairs_.contains({other, service});
			const bool outbound = pairs_.contains({service, other});
			if (other == service || (!inbound && !outbound)) continue;
			portus::Json::Array scopes;
			if (const auto granted = scopes_.find(other); granted != scopes_.end()) {
				for (const auto& scope : granted->second) scopes.push_back(portus::Json(scope));
			}
			peers.push_back(portus::Json::object({{"service", other}, {"keys", portus::Json::Array{portus::Json(key)}}, {"generation", 1}, {"inbound", inbound},
				{"outbound", outbound}, {"scopes", std::move(scopes)}}));
		}
		return portus::Json::object({{"revision", "r" + std::to_string(revision_)},
			{"signingKeys", portus::Json::Array{portus::Json::object({{"kid", "k1"}, {"publicKey", portus::base64_encode(raw_public_key())}})}},
			{"peers", std::move(peers)}});
	}
	std::string raw_public_key() const {
		std::string out(32, '\0');
		std::size_t size = out.size();
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の C API へ渡すバイト型への読み替え
		EVP_PKEY_get_raw_public_key(signing_.get(), reinterpret_cast<unsigned char*>(out.data()), &size);
		return out;
	}
	std::string token(const std::string& audience, const std::string& key, const std::string& service) const {
		const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		const auto payload = portus::Json::object({{"kind", "service"}, {"sub", service}, {"aud", audience}, {"scope", ""},
																	  {"cnf", portus::Json::object({{"spki", key}})}, {"gen", 1}, {"iat", ana::format_time(now)},
																	  {"exp", ana::format_time(now + kLifeMs)}, {"jti", shared::random_uuid()}})
									 .dump();
		//PAE("v4.public.", payload, "", "")
		std::string signed_text = le64(4);
		for (const std::string& piece : {std::string("v4.public."), payload, std::string(), std::string()}) signed_text += le64(piece.size()) + piece;
		const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
		std::string signature(64, '\0');
		std::size_t size = signature.size();
		EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, signing_.get());
		//NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast): 同上
		EVP_DigestSign(context.get(), reinterpret_cast<unsigned char*>(signature.data()), &size, reinterpret_cast<const unsigned char*>(signed_text.data()),
			signed_text.size());
		//NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
		return "v4.public." + portus::base64url_encode(payload + signature);
	}
	static std::string le64(std::uint64_t value) {
		std::string out;
		for (int i = 0; i < 8; ++i, value >>= 8U) out.push_back(static_cast<char>(value & 0xffU));
		return out;
	}

	void open_session(const celeritas::Request& request, const celeritas::Reply& reply) {
		const std::lock_guard lock(mutex_);
		++opened_;
		const auto& service = request.caller.service;
		auto& session = sessions_[service];
		session.key = request.params.at("key").as_string();
		session.token = token(chain::kCernereService, session.key, service);
		reply.finish(bytes(portus::Json::object({{"session", "s" + std::to_string(opened_)}, {"token", session.token}, {"expiresInMs", kLifeMs},
			{"register", register_for(service)}})));
	}
	void issue(const celeritas::Request& request, const celeritas::Reply& reply) {
		const std::lock_guard lock(mutex_);
		const auto audience = request.params.at("audience").as_string();
		const auto& service = request.caller.service;
		if (!pairs_.contains({service, audience})) reply.refuse({.code = 0x0504});
		else reply.finish(bytes(portus::Json::object({{"token", token(audience, sessions_.at(service).key, service)}, {"expiresInMs", kLifeMs}})));
	}
	//変わるまで待たせる (本物は 10 秒で空を返す。試験はそれより短い)
	void wait(const celeritas::Request& request, const celeritas::Reply& reply) {
		const std::lock_guard lock(mutex_);
		if (request.params.at("revision").as_string() != "r" + std::to_string(revision_)) {
			reply.finish(bytes(portus::Json::object({{"register", register_for(request.caller.service)}})));
		} else {
			sessions_.at(request.caller.service).waiting = reply;
		}
	}

	static constexpr std::int64_t kLifeMs = 900000;
	const OwnedKey signing_ = make_key();
	std::mutex mutex_;
	std::map<std::string, std::string> keys_;
	std::map<std::string, std::vector<std::string>> scopes_;
	std::set<std::pair<std::string, std::string>> pairs_;
	int revision_ = 1;
	int opened_ = 0;
	struct Session {
		std::string key;
		std::string token;
		std::optional<celeritas::Reply> waiting{};
	};
	std::map<std::string, Session> sessions_;	//つないだサービス → 今のセッション
	std::unique_ptr<celeritas::Node> node_;
};

} // namespace concordia::test
