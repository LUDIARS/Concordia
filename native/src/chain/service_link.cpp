// Domain: service-chain
#include "chain/service_link.hpp"

#include <portus/cbor.hpp>
#include <portus/tls_mutual.hpp>

#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::chain {

namespace {

//Cernere へ要求を 1 つ送って待つ。理由は番号だけで、相手の文は載せない
portus::ServiceLinkAnswer call_cernere(const celeritas::Peer& cernere, portus::ServiceLinkOperation operation, const std::string& service_auth,
	const portus::Json& params, std::chrono::milliseconds wait) {
	auto body = portus::cbor_encode(params).bytes;
	if (!body) return {std::nullopt, "the request cannot be encoded"};
	auto answer = cernere.call({.operation = std::to_underlying(operation),
								   .contract_version = portus::kServiceLinkVersion,
								   .service_auth = service_auth,
								   .subject_auth = {},
								   .params = std::move(*body)},
		wait);
	if (answer.body) return {std::move(answer.body), {}};
	if (answer.refused) return {std::nullopt, "refused (error " + std::to_string(answer.refused->code) + ")"};
	return {std::nullopt, std::string(celeritas::to_string(answer.lost))};
}

bool carried_from_workers(std::uint16_t operation) { return operation >= kRunRelayLauncher && operation <= kRunRelayHarness; }

} // namespace

ServiceLink::ServiceLink(Started, const LinkConfig& config)
	: trust_(config.own_service, {.service = kCernereService, .keys = config.cernere_keys}) {}

std::expected<std::unique_ptr<ServiceLink>, std::string> ServiceLink::start(const LinkConfig& config, const Log& log, const MakeOperations& operations) {
	std::string certificate;
	try {
		certificate = portus::tls_self_signed(config.private_key_pem);
	} catch (const std::invalid_argument&) {
		return std::unexpected("CONCORDIA_SERVICE_LINK_KEY を Ed25519 の秘密鍵として読めない");
	}
	auto out = std::make_unique<ServiceLink>(Started(), config);
	celeritas::NodeOptions options;
	options.service = config.own_service;
	options.identity = {.certificate_pem = certificate, .private_key_pem = config.private_key_pem};
	options.peer_check = [&trust = out->trust_](const celeritas::PeerKey& key) { return trust.service_for_key(key.sha256); };
	//ワーカーの取り次ぎだけを受けるときは、同じ PC の名前を取らない
	options.local = operations && (config.delegation || !config.remote);
	if (config.remote) options.remote = celeritas::RemoteListener{.address = config.remote->address, .port = config.remote->port};
	if (operations) {
		options.local_name = config.own_local_name;
		options.operations = operations(out->trust_);
		options.verify = [&trust = out->trust_](const celeritas::Credentials& credentials) -> std::optional<celeritas::Caller> {
			//委託は同じ PC からだけ受ける。別の PC から受けるのは、ワーカーの取り次ぎだけ
			if (credentials.route == celeritas::Route::Remote && !carried_from_workers(credentials.operation)) return std::nullopt;
			//利用者の証明を受ける操作は無い。付いていたら、確かめられないので断る
			if (!credentials.subject_auth.empty()) return std::nullopt;
			if (!trust.accepts({credentials.service_auth, credentials.connected_service, credentials.connected_key})) return std::nullopt;
			return celeritas::Caller{.service = credentials.connected_service, .subject = {}};
		};
	}
	options.log = log;
	auto started = celeritas::Node::start(std::move(options));
	if (!started.node) return std::unexpected("サービス間の通信を始められない (" + std::string(celeritas::to_string(started.error)) + ")");
	out->node_ = std::move(started.node);
	portus::ServiceSessionOptions session;
	session.client_id = config.client_id;
	session.client_secret = config.client_secret;
	session.key_sha256 = portus::tls_key_sha256(certificate).value_or("");
	session.call = [cernere = out->peer(kCernereService, config.cernere)](
					   portus::ServiceLinkOperation operation, const std::string& service_auth, const portus::Json& params, std::chrono::milliseconds wait) {
		return call_cernere(cernere, operation, service_auth, params, wait);
	};
	session.changed = [link = out.get()] {
		link->node_->recheck_peers();
		const std::lock_guard lock(link->changed_mutex_);
		if (link->changed_) link->changed_();
	};
	session.log = log;
	out->session_ = std::make_unique<portus::ServiceSession>(out->trust_, std::move(session));
	out->session_->start();
	return out;
}

ServiceLink::~ServiceLink() { stop(); }

void ServiceLink::on_authority_change(std::function<void()> changed) {
	const std::lock_guard lock(changed_mutex_);
	changed_ = std::move(changed);
}

celeritas::Peer ServiceLink::peer(const char* service, const PeerPlace& place) const {
	return node_->peer({.service = service, .local_name = place.local_name, .url = place.url, .local = !place.remote_only});
}
std::uint16_t ServiceLink::remote_port() const { return node_->remote_port(); }
std::string ServiceLink::service_auth(std::string_view service) { return session_ ? session_->token_for(service).value_or("") : std::string(); }
void ServiceLink::forget_auth(std::string_view service) { session_->forget_token(service); }

void ServiceLink::stop() {
	//待っている要求を先に戻す。セッションの糸は、それで抜ける
	if (node_) node_->stop();
	if (session_) session_->stop();
}

} // namespace concordia::chain
