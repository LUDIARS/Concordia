// Domain: ana-engine
#include "ana/wire/tls_server.hpp"

#include "ana/wire/envelope.hpp"
#include "ana/wire/link.hpp"

#include <boost/asio.hpp>

#include <array>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace concordia::ana::wire {

namespace net = boost::asio;
using tcp = net::ip::tcp;
using boost::system::error_code;

namespace {

constexpr std::chrono::milliseconds kAcceptRetry{100};
//受け口そのものが返すエラー。番号が揃わなければ開かない
constexpr std::array kOwnErrors{ErrorCode::version_unsupported, ErrorCode::unauthenticated, ErrorCode::busy, ErrorCode::unavailable};

CallFailure refuse(ErrorCode code, std::string message, bool retryable = false) {
	return CallFailure{CallFailure::Kind::refused, code, retryable, std::move(message), {}};
}

//1 つの要求。answered の後は何も返さない
struct Exchange {
	Exchange(net::io_context& ioc, std::uint32_t request_id) : id(request_id), timer(ioc) {}
	std::uint32_t id;
	bool answered = false;
	net::steady_timer timer;
};
struct Session {
	explicit Session(net::io_context& ioc) : timer(ioc) {}
	std::shared_ptr<Link> link;
	net::steady_timer timer;	//handshake の待ち
	std::string service;
	std::map<std::uint32_t, std::shared_ptr<Exchange>> waiting;
	std::size_t running = 0;	//働き手に渡して、まだ終わっていない数
};
using SessionPtr = std::shared_ptr<Session>;

} // namespace

//mutex を持たない: 状態は io の糸だけが触り、働き手は結果を io の糸へ渡す
struct TlsServer::Impl {
	TlsServerOptions options;
	Verifier verify;
	std::map<Operation, Handler> handlers;
	TlsPeers peers;
	std::optional<net::ssl::context> tls;
	net::io_context ioc{1};
	std::optional<net::executor_work_guard<net::io_context::executor_type>> guard;
	tcp::acceptor acceptor{ioc};
	net::steady_timer accept_timer{ioc};
	std::uint16_t bound_port = 0;
	std::set<SessionPtr> sessions;
	std::unique_ptr<net::thread_pool> workers;
	std::thread thread;
	std::once_flag stopped;

	Impl(TlsServerOptions o, Verifier v, std::map<Operation, Handler> h) : options(std::move(o)), verify(std::move(v)), handlers(std::move(h)) {
		peers.alpn = options.registry.alpn;
		for (const auto& [key, service] : options.peers) peers.keys.insert(key);
	}

	void log(const std::string& message) const {
		if (options.log) options.log(message);
	}
	std::optional<ContractError> listen() {
		error_code ec;
		const auto address = net::ip::make_address(options.address, ec);
		if (ec) return ContractError{"address", "IP が要る"};
		try {
			const tcp::endpoint endpoint(address, options.port);
			acceptor.open(endpoint.protocol());
			acceptor.set_option(net::socket_base::reuse_address(true));
			acceptor.bind(endpoint);
			acceptor.listen();
			bound_port = acceptor.local_endpoint().port();
		} catch (const boost::system::system_error& error) {
			return ContractError{"port", "待ち受けられない: " + error.code().message()};
		}
		return std::nullopt;
	}

	void accept() {
		acceptor.async_accept([this](const error_code& ec, tcp::socket socket) {
			if (!acceptor.is_open()) return;
			if (ec) {
				//記述子の枯渇などで空回りしない
				accept_timer.expires_after(kAcceptRetry);
				accept_timer.async_wait([this](const error_code& stopped_waiting) {
					if (!stopped_waiting && acceptor.is_open()) accept();
				});
				return;
			}
			if (sessions.size() < options.max_connections) begin(std::move(socket));
			else log("wire: 接続を断った (接続数の上限)");
			accept();
		});
	}
	void begin(tcp::socket socket) {
		error_code ignored;
		socket.set_option(tcp::no_delay(true), ignored);
		const auto session = std::make_shared<Session>(ioc);
		session->link = std::make_shared<Link>(std::move(socket), *tls, LinkOptions{options.registry.max_frame_bytes, options.ping_interval, options.pong_timeout});
		sessions.insert(session);
		session->timer.expires_after(options.handshake_timeout);
		session->timer.async_wait([session](const error_code& ec) {
			if (!ec && session->service.empty()) session->link->close("handshake の待ち上限");
		});
		session->link->handshake(net::ssl::stream_base::server, [this, session](const error_code& ec) {
			session->timer.cancel();
			const auto peer = ec || session->link->closed() ? options.peers.end() : options.peers.find(session->link->peer_key());
			if (peer == options.peers.end()) {
				log("wire: 接続を断った (handshake: " + ec.message() + ")");
				session->link->close("handshake の失敗");
				sessions.erase(session);
				return;
			}
			session->service = peer->second;
			session->link->open({.frame = [this, session](Frame frame) { on_frame(session, std::move(frame)); },
				.closed = [this, session](const std::string& reason) { on_closed(session, reason); }});
		});
	}
	void on_closed(const SessionPtr& session, const std::string& reason) {
		log("wire: 接続が閉じた (" + session->service + "): " + reason);
		for (const auto& [id, exchange] : std::exchange(session->waiting, {})) {
			exchange->answered = true;
			exchange->timer.cancel();
		}
		sessions.erase(session);
	}

	void on_frame(const SessionPtr& session, Frame frame) {
		if (frame.kind != FrameKind::request) return session->link->close("相手が応答を送ってきた");
		if (session->waiting.contains(frame.request_id)) return session->link->close("応答待ちの requestId の重複");
		const auto exchange = std::make_shared<Exchange>(ioc, frame.request_id);
		session->waiting.emplace(exchange->id, exchange);

		const auto reject = [&](ErrorCode code, std::string message, bool retryable = false) { answer(session, exchange, std::unexpected(refuse(code, std::move(message), retryable))); };

		auto request = decode_request(frame.body);
		if (!request) return reject(ErrorCode::transport_malformed, "bad request: " + request.error().path);
		const auto operation = options.registry.operation_of(request->operation);
		const auto handler = operation ? handlers.find(*operation) : handlers.end();
		if (handler == handlers.end()) return reject(ErrorCode::transport_operation_unknown, "unknown operation");
		if (request->contract_version != options.registry.contract_version) return reject(ErrorCode::version_unsupported, "unsupported contract version");
		if (request->service_auth.empty()) return reject(ErrorCode::unauthenticated, "service credential required");
		if (session->running >= options.max_in_flight) return reject(ErrorCode::busy, "too many requests", true);

		exchange->timer.expires_after(options.answer_timeout);
		exchange->timer.async_wait([this, session, exchange](const error_code& ec) {
			if (!ec) answer(session, exchange, std::unexpected(refuse(ErrorCode::unavailable, "not finished in time", true)));
		});
		session->running += 1;
		Credentials credentials{*operation, session->service, std::move(request->service_auth), std::move(request->subject_auth)};
		net::post(*workers, [this, session, exchange, handle = &handler->second, credentials = std::move(credentials), params = std::move(request->params)] {
			auto result = run(*handle, credentials, params);
			net::post(ioc, [this, session, exchange, result = std::move(result)] {
				session->running -= 1;
				answer(session, exchange, result);
			});
		});
	}

	//働き手の糸
	CallResult<Json> run(const Handler& handle, const Credentials& credentials, const std::string& params) const noexcept {
		const auto caller = verified(credentials);
		if (!caller) return std::unexpected(refuse(ErrorCode::unauthenticated, "credential rejected"));
		const auto value = decode_map(params, options.registry.max_frame_bytes);
		if (!value) return std::unexpected(refuse(ErrorCode::transport_malformed, "bad params"));
		try {
			return handle(*caller, *value);
		} catch (...) {
			//例外の文には params が入りうるので出さない
			log("wire: ハンドラが例外で終わった (" + std::string(ana::name_of(credentials.operation)) + ")");
			return std::unexpected(refuse(ErrorCode::unavailable, "internal error"));
		}
	}
	std::optional<VerifiedCaller> verified(const Credentials& credentials) const noexcept {
		std::optional<VerifiedCaller> caller;
		try {
			caller = verify(credentials);
		} catch (...) {
			log("wire: 資格の検証が例外で終わった");
		}
		if (!caller) return std::nullopt;
		//接続の相手と資格の主体が違う
		if (caller->service != credentials.connected_service) return std::nullopt;
		//証明の付いた要求を、人のいない要求に読み替えない。その逆も
		if (caller->subject.has_value() == credentials.subject_auth.empty()) return std::nullopt;
		return caller;
	}

	void answer(const SessionPtr& session, const std::shared_ptr<Exchange>& exchange, const CallResult<Json>& result) {
		if (std::exchange(exchange->answered, true)) return;
		exchange->timer.cancel();
		session->waiting.erase(exchange->id);
		auto bytes = result ? response_frame(exchange->id, *result) : error_frame(exchange->id, result.error());
		if (!bytes && result) {
			log("wire: 応答を送れない: " + bytes.error().text());
			bytes = error_frame(exchange->id, refuse(ErrorCode::unavailable, "reply cannot be sent"));
		}
		if (!bytes) {
			log("wire: エラーを送れない: " + bytes.error().text());
			return session->link->close("返せるエラーが無い");
		}
		session->link->send(std::move(*bytes));
	}
	[[nodiscard]] Checked<std::string> response_frame(std::uint32_t id, const Replied<Json>& reply) const {
		auto body = encode_reply(reply);
		if (!body) return body;
		return encode_frame({FrameKind::response, id, std::move(*body)}, options.registry.max_frame_bytes);
	}
	[[nodiscard]] Checked<std::string> error_frame(std::uint32_t id, const CallFailure& failure) const {
		const auto code = options.registry.number_of(failure.code);
		if (!code) return std::unexpected(ContractError{std::string(ana::name_of(failure.code)), "番号が割り当てられていない"});
		auto diagnostics = encode_diagnostics(failure.trace);
		if (!diagnostics) return diagnostics;
		auto body = encode_error({*code, failure.retryable, is_text(failure.message) ? failure.message : std::string(), std::move(*diagnostics)});
		if (!body) return body;
		return encode_frame({FrameKind::error, id, std::move(*body)}, options.registry.max_frame_bytes);
	}

	void shut_down() {
		error_code ignored;
		acceptor.close(ignored);
		accept_timer.cancel();
		//閉じると sessions から抜けるので写しを回す
		for (const auto& session : std::set(sessions)) {
			session->timer.cancel();
			session->link->close("停止した");
		}
	}
};

TlsServer::TlsServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TlsServer::~TlsServer() { stop(); }

Checked<std::unique_ptr<TlsServer>> TlsServer::start(TlsServerOptions options, Verifier verify, std::map<Operation, Handler> handlers) {
	const auto failure = [](const char* path, std::string message) { return std::unexpected(ContractError{path, std::move(message)}); };
	if (!verify) return failure("verify", "資格の検証器が無い");
	if (options.workers == 0 || options.max_connections == 0 || options.max_in_flight == 0) return failure("limits", "1 以上");
	if (options.registry.max_frame_bytes <= kFixedBytes) return failure("registry", "フレームの上限が無い");
	for (const auto& [operation, handler] : handlers) {
		if (!handler || !options.registry.number_of(operation)) return failure("handlers", std::string(ana::name_of(operation)) + " の番号かハンドラが無い");
	}
	for (const auto code : kOwnErrors) {
		if (!options.registry.number_of(code)) return failure("errors", std::string(ana::name_of(code)) + " の番号が割り当てられていない");
	}
	for (const auto& [key, service] : options.peers) {
		if (!is_id(service)) return failure("peers", "サービスの code でない");
	}
	auto impl = std::make_unique<Impl>(std::move(options), std::move(verify), std::move(handlers));
	auto context = make_server_context(impl->options.identity, impl->peers);
	if (!context) return std::unexpected(context.error());
	impl->tls.emplace(context->release());
	if (auto error = impl->listen()) return std::unexpected(std::move(*error));
	impl->workers = std::make_unique<net::thread_pool>(impl->options.workers);
	impl->guard.emplace(impl->ioc.get_executor());
	impl->accept();
	impl->thread = std::thread([&ioc = impl->ioc] { ioc.run(); });
	return std::make_unique<TlsServer>(std::move(impl));
}

std::uint16_t TlsServer::port() const { return impl_->bound_port; }

void TlsServer::stop() {
	std::call_once(impl_->stopped, [this] {
		//先に受け付けを止める。働き手が終わってから io の糸を止めないと、結果の受け渡し先が無くなる
		net::post(impl_->ioc, net::use_future([impl = impl_.get()] { impl->shut_down(); })).get();
		impl_->workers->join();
		impl_->guard.reset();
		impl_->thread.join();
	});
}

Handler report_event_handler(std::uint16_t contract_version, std::function<CallResult<ReportEventReply>(const VerifiedCaller&, const ReportEventRequest&)> handle) {
	return [contract_version, handle = std::move(handle)](const VerifiedCaller& caller, const Json& params) -> CallResult<Json> {
		const auto request = parse_report_event_request(params);
		//理由は項目の場所だけ。値は返さない
		if (!request) return std::unexpected(refuse(ErrorCode::invalid_argument, "invalid: " + request.error().path));
		if (request->target.pin.contract_version != contract_version) return std::unexpected(refuse(ErrorCode::invalid_argument, "invalid: report-event.target.pin.contractVersion"));
		auto reply = handle(caller, *request);
		if (!reply) return std::unexpected(std::move(reply.error()));
		return Replied<Json>{to_json(reply->data), std::move(reply->chain_state), std::move(reply->trace)};
	};
}

} // namespace concordia::ana::wire
