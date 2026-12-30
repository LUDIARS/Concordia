#include "http/ws_server.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <ctime>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace concordia::http {

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

//WS フレームの上限。受信は捨てるだけなので federation の口と同じ 64KiB で足りる
constexpr std::size_t kMaxWsFrameBytes = 64 * 1024;
//pong が返らない接続を切るまで。Beast の keep-alive ping がこの間隔の半分で ping を出す
//(TS 版は 25 秒ごとに ping し、pong が無ければ次の回で切る)
constexpr std::chrono::seconds kWsIdleTimeout{60};
//last_seen_at の書き込み間隔。ping/pong のたびに DB を書かない
constexpr std::int64_t kTouchIntervalSec = 10;

std::string query_value(const std::string& query, std::string_view name) {
	std::size_t pos = 0;
	while (pos <= query.size()) {
		const auto amp = query.find('&', pos);
		const std::string_view pair(query.data() + pos, (amp == std::string::npos ? query.size() : amp) - pos);
		const auto eq = pair.find('=');
		if (pair.substr(0, eq) == name) {
			std::string raw(eq == std::string_view::npos ? std::string_view() : pair.substr(eq + 1));
			std::replace(raw.begin(), raw.end(), '+', ' ');
			const auto decoded = lapilli::url::decode_uri_component(raw);
			return decoded ? *decoded : raw;
		}
		if (amp == std::string::npos) break;
		pos = amp + 1;
	}
	return std::string();
}

//metadata が持つ enrollment (concordia_spawn_id)。TS 版 recordedSpawnId と同じ読み方:
//秘密を持たなければ空、壊れていれば nullopt (手動セッションとみなすと認証迂回になる)
std::optional<std::string> recorded_spawn_id(const std::optional<std::string>& metadata) {
	if (!metadata || metadata->empty()) return std::string();
	const auto parsed = lapilli::json::try_parse(*metadata);
	if (!parsed || !parsed->is_object()) return std::nullopt;
	const auto it = parsed->find("concordia_spawn_id");
	if (it == parsed->end()) return std::string();
	if (!it->is_string()) return std::nullopt;
	const std::string value = lapilli::text::js_trim(it->get<std::string>());
	if (value.empty()) return std::nullopt;
	return value;
}

bool secrets_match(std::string_view expected, std::string_view supplied) {
	std::size_t diff = expected.size() ^ supplied.size();
	const std::size_t n = std::max(expected.size(), supplied.size());
	for (std::size_t i = 0; i < n; ++i) {
		const char a = i < expected.size() ? expected[i] : '\0';
		const char b = i < supplied.size() ? supplied[i] : '\0';
		diff |= static_cast<unsigned char>(a ^ b);
	}
	return diff == 0;
}

} // namespace

struct Session;

struct WsHttpServer::Impl {
	struct Shared {
		lapilli::http::ServerOptions options;
		Handler handler;
		WsServerDeps deps;
		std::atomic<std::size_t> open{0};
		std::atomic<std::size_t> ws_open{0};
		std::atomic<bool> stopping{false};
		std::mutex sessions_mutex;
		std::vector<std::weak_ptr<Session>> sessions;

		void log(const std::string& message) const {
			if (deps.log) deps.log(message);
		}
		std::int64_t now_sec() const {
			return deps.now_sec ? deps.now_sec() : static_cast<std::int64_t>(std::time(nullptr));
		}
	};

	std::shared_ptr<Shared> shared = std::make_shared<Shared>();
	std::shared_ptr<net::io_context> io;
	tcp::acceptor acceptor;
	std::optional<net::signal_set> signals;
	std::uint16_t bound = 0;
	std::vector<std::thread> threads;
	std::mutex threads_mutex;

	Impl(lapilli::http::ServerOptions options, Handler handler, WsServerDeps deps)
		: io(std::make_shared<net::io_context>(static_cast<int>(std::max(1u, options.threads)))), acceptor(*io) {
		shared->options = std::move(options);
		shared->handler = std::move(handler);
		shared->deps = std::move(deps);
	}
	void accept();
	void halt() {
		shared->stopping = true;
		io->stop();
	}
};

namespace {

using Shared = WsHttpServer::Impl::Shared;

//応答の受け皿。捨てられたら 500 (lapilli の Responder と同じ)
struct AnswerState {
	std::shared_ptr<Session> session;
	std::atomic<bool> sent{false};
	explicit AnswerState(std::shared_ptr<Session> owner) : session(std::move(owner)) {}
	~AnswerState();
	bool deliver(ServerResponse response);
};

} // namespace

struct Session : std::enable_shared_from_this<Session> {
	Session(tcp::socket socket, std::shared_ptr<Shared> server, std::shared_ptr<net::io_context> io)
		: io_(std::move(io)), stream_(std::move(socket)), server_(std::move(server)) {
		beast::error_code ignored;
		const auto remote = stream_.socket().remote_endpoint(ignored);
		if (!ignored) {
			remote_address_ = remote.address().to_string();
			remote_port_ = remote.port();
		}
	}
	~Session() { server_->open.fetch_sub(1); }

	void start() {
		net::dispatch(stream_.get_executor(), [self = shared_from_this()] { self->read_http(); });
	}
	//server の停止後 (I/O の糸が止まってから) に呼ぶ
	void abort() {
		if (ws_) finish_ws();
		close_socket();
	}
	[[nodiscard]] bool stopping() const { return server_->stopping.load(); }
	void post_response(ServerResponse response) {
		net::post(stream_.get_executor(),
			[self = shared_from_this(), response = std::move(response)]() mutable {
				self->write_http(std::move(response), self->keep_alive_);
			});
	}

private:
	const lapilli::http::ServerLimits& limits() const { return server_->options.limits; }

	void read_http() {
		if (server_->stopping) return close_socket();
		parser_.emplace();
		parser_->header_limit(static_cast<std::uint32_t>(std::min<std::size_t>(limits().header_bytes, 0xFFFFFFFFu)));
		parser_->body_limit(static_cast<std::uint64_t>(limits().body_bytes));
		stream_.expires_after(limits().read_timeout);
		bhttp::async_read(stream_, buffer_, *parser_,
			[self = shared_from_this()](beast::error_code error, std::size_t) { self->on_http(error); });
	}

	void error_response(int status, const char* code) {
		head_ = false;
		write_http(ServerResponse::json(status, std::string(R"({"error":")") + code + "\"}"), false);
	}

	ServerRequest to_request(const bhttp::request<bhttp::string_body>& message) const {
		ServerRequest request;
		request.method = std::string(message.method_string());
		request.target = std::string(message.target());
		const auto question = request.target.find('?');
		request.path = request.target.substr(0, question);
		if (question != std::string::npos) request.query = request.target.substr(question + 1);
		for (const auto& field : message)
			request.headers.emplace_back(std::string(field.name_string()), std::string(field.value()));
		request.body = message.body();
		request.remote_address = remote_address_;
		request.remote_port = remote_port_;
		request.version = static_cast<int>(message.version());
		request.keep_alive = message.keep_alive();
		return request;
	}

	void on_http(beast::error_code error) {
		if (error == bhttp::error::body_limit) return error_response(413, "payload_too_large");
		if (error == bhttp::error::header_limit) return error_response(431, "header_too_large");
		if (error == bhttp::error::end_of_stream || error == beast::error::timeout ||
			error == net::error::operation_aborted || error == net::error::connection_reset || error == net::error::eof) {
			return close_socket();
		}
		if (error) return error_response(400, "bad_request");
		auto message = parser_->release();
		++served_;
		keep_alive_ = message.keep_alive() && served_ < limits().requests_per_connection && !server_->stopping;
		head_ = message.method() == bhttp::verb::head;
		stream_.expires_never();

		ServerRequest request = to_request(message);
		//Lictor の生存通知だけを WS として引き取る。他の upgrade は HTTP の口へ流す (404 になる)
		if (websocket::is_upgrade(message) && request.path == "/ws") {
			start_ws(std::move(message), request);
			return;
		}
		auto state = std::make_shared<AnswerState>(shared_from_this());
		state_ = state;
		if (limits().handler_timeout.count() > 0) {
			timer_.emplace(stream_.get_executor());
			timer_->expires_after(limits().handler_timeout);
			timer_->async_wait([weak = std::weak_ptr<AnswerState>(state)](beast::error_code wait_error) {
				if (wait_error) return;
				if (auto alive = weak.lock()) alive->deliver(ServerResponse::json(503, R"({"error":"handler_timeout"})"));
			});
		}
		try {
			server_->handler(std::move(request),
				[state](ServerResponse response) { return state->deliver(std::move(response)); });
		} catch (...) {
			state->deliver(ServerResponse::json(500, R"({"error":"internal_error"})"));
		}
	}

	void write_http(ServerResponse response, bool keep_alive) {
		if (timer_) timer_->cancel();
		auto message = std::make_shared<bhttp::response<bhttp::string_body>>(static_cast<bhttp::status>(response.status), 11);
		for (const auto& [name, value] : response.headers) message->insert(name, value);
		message->keep_alive(keep_alive);
		message->body() = std::move(response.body);
		message->prepare_payload();
		if (head_) message->body().clear();
		stream_.expires_after(limits().write_timeout);
		auto done = [self = shared_from_this(), message, keep_alive](beast::error_code error, std::size_t) {
			if (error || !keep_alive) return self->close_socket();
			self->read_http();
		};
		if (head_) {
			auto serializer = std::make_shared<bhttp::response_serializer<bhttp::string_body>>(*message);
			bhttp::async_write_header(stream_, *serializer,
				[serializer, done = std::move(done)](beast::error_code error, std::size_t n) mutable { done(error, n); });
		} else {
			bhttp::async_write(stream_, *message, std::move(done));
		}
	}

	void close_socket() {
		beast::error_code ignored;
		if (ws_) {
			beast::get_lowest_layer(*ws_).socket().shutdown(tcp::socket::shutdown_both, ignored);
			beast::get_lowest_layer(*ws_).close();
		} else {
			stream_.socket().shutdown(tcp::socket::shutdown_both, ignored);
			stream_.close();
		}
	}

	//--- WS /ws ---

	void start_ws(bhttp::request<bhttp::string_body> upgrade, const ServerRequest& request) {
		if (!server_->deps.authorize_upgrade) return error_response(403, "forbidden");
		{
			bool allowed = false;
			try {
				allowed = server_->deps.authorize_upgrade(request);
			} catch (...) {
				allowed = false;
			}
			if (!allowed) return error_response(403, "forbidden");
		}
		const std::string claimed = query_value(request.query, "session");
		//TS 版 readSessionId と同じ: 1〜128 文字でなければ名乗り無し (observer) として扱う
		if (!claimed.empty() && claimed.size() <= 128) ws_session_id_ = claimed;
		const std::string enrollment = lapilli::text::js_trim(query_value(request.query, "enrollment"));

		//claim の判定。拒否も upgrade を受けてから 1008 で閉じる (Lictor が再接続を止める合図)
		if (ws_session_id_ && server_->deps.sessions) {
			const auto row = server_->deps.sessions->find(*ws_session_id_);
			if (!row) {
				ws_reject_ = "unknown session id";
			} else {
				const auto expected = recorded_spawn_id(row->metadata);
				if (!expected || (!expected->empty() && !secrets_match(*expected, enrollment)))
					ws_reject_ = "invalid session enrollment";
			}
			if (ws_reject_) {
				server_->log("ws session claim rejected: " + *ws_reject_ + " (session " + *ws_session_id_ +
					", remote " + remote_address_ + ")");
			}
		}

		ws_.emplace(stream_.release_socket());
		websocket::stream_base::timeout timeout{};
		timeout.handshake_timeout = std::chrono::seconds(10);
		timeout.idle_timeout = kWsIdleTimeout;
		timeout.keep_alive_pings = true;
		ws_->set_option(timeout);
		ws_->read_message_max(kMaxWsFrameBytes);
		ws_->text(true);
		//pong は生存の証拠。last_seen_at を進める (間隔を空けて書く)
		ws_->control_callback([weak = weak_from_this()](websocket::frame_type kind, beast::string_view) {
			if (kind != websocket::frame_type::pong) return;
			if (auto self = weak.lock()) self->touch_ws();
		});
		ws_->async_accept(upgrade, [self = shared_from_this()](beast::error_code error) { self->on_ws_accept(error); });
	}

	void on_ws_accept(beast::error_code error) {
		if (error) return finish_ws();
		server_->ws_open.fetch_add(1);
		ws_counted_ = true;
		if (ws_reject_) {
			close_ws(websocket::close_code::policy_error, *ws_reject_);
			read_ws();
			return;
		}
		if (ws_session_id_ && server_->deps.sessions) {
			const auto now = server_->now_sec();
			const auto after = server_->deps.sessions->ws_connected(*ws_session_id_, now);
			if (!after) {	//照合の間に消えた行
				close_ws(websocket::close_code::policy_error, "unknown session id");
				read_ws();
				return;
			}
			ws_registered_ = true;
			last_touch_sec_ = now;
			server_->log("ws session connected (session " + *ws_session_id_ + ", ws_clients " +
				std::to_string(*after) + ", remote " + remote_address_ + ")");
		}
		//hello。registered は付けない (付けると受け手が登録済みの意味で読むため)
		lapilli::Json hello = lapilli::Json::object();
		hello["v"] = 1;
		hello["type"] = "hello";
		hello["service"] = "concordia";
		hello["ts"] = server_->now_sec();
		if (ws_session_id_)
			hello["session_id"] = *ws_session_id_;
		else
			hello["session_id"] = nullptr;
		auto text = std::make_shared<std::string>(lapilli::json::stringify(hello));
		ws_->async_write(net::buffer(*text),
			[self = shared_from_this(), text](beast::error_code write_error, std::size_t) {
				if (write_error) self->finish_ws();
			});
		read_ws();
	}

	void read_ws() {
		ws_->async_read(buffer_, [self = shared_from_this()](beast::error_code error, std::size_t) {
			if (error) return self->finish_ws();
			//受信フレームは捨てる (配送は持たない)。届いたこと自体が生存の証拠
			self->buffer_.consume(self->buffer_.size());
			self->touch_ws();
			self->read_ws();
		});
	}

	void touch_ws() {
		if (!ws_registered_ || !ws_session_id_ || !server_->deps.sessions) return;
		const auto now = server_->now_sec();
		if (now - last_touch_sec_ < kTouchIntervalSec) return;
		last_touch_sec_ = now;
		server_->deps.sessions->touch(*ws_session_id_, now);
	}

	void close_ws(websocket::close_code code, const std::string& reason) {
		if (ws_close_queued_) return;
		ws_close_queued_ = true;
		websocket::close_reason why(code);
		why.reason = reason;
		ws_->async_close(why, [self = shared_from_this()](beast::error_code) { self->finish_ws(); });
	}

	//切断の後始末は 1 回だけ (ws_clients の減算と last_seen_at)
	void finish_ws() {
		if (ws_finished_) return;
		ws_finished_ = true;
		if (ws_counted_) {
			ws_counted_ = false;
			server_->ws_open.fetch_sub(1);
		}
		if (ws_registered_ && ws_session_id_ && server_->deps.sessions) {
			ws_registered_ = false;
			const auto after = server_->deps.sessions->ws_disconnected(*ws_session_id_, server_->now_sec());
			server_->log("ws session disconnected (session " + *ws_session_id_ + ", ws_clients " +
				(after ? std::to_string(*after) : std::string("?")) + ")");
		}
		close_socket();
	}

	std::shared_ptr<net::io_context> io_;
	beast::tcp_stream stream_;
	beast::flat_buffer buffer_{8 * 1024};
	std::optional<bhttp::request_parser<bhttp::string_body>> parser_;
	std::shared_ptr<Shared> server_;
	std::optional<net::steady_timer> timer_;
	std::weak_ptr<AnswerState> state_;
	std::string remote_address_;
	std::uint16_t remote_port_ = 0;
	std::size_t served_ = 0;
	bool keep_alive_ = false;
	bool head_ = false;

	std::optional<websocket::stream<beast::tcp_stream>> ws_;
	std::optional<std::string> ws_session_id_;
	std::optional<std::string> ws_reject_;
	bool ws_registered_ = false;
	bool ws_counted_ = false;
	bool ws_close_queued_ = false;
	bool ws_finished_ = false;
	std::int64_t last_touch_sec_ = 0;
};

namespace {

AnswerState::~AnswerState() {
	if (!sent.exchange(true) && session && !session->stopping())
		session->post_response(ServerResponse::json(500, R"({"error":"no_response"})"));
}

bool AnswerState::deliver(ServerResponse response) {
	if (sent.exchange(true)) return false;
	if (session->stopping()) return false;
	session->post_response(std::move(response));
	return true;
}

} // namespace

void WsHttpServer::Impl::accept() {
	acceptor.async_accept(net::make_strand(*io), [this](beast::error_code error, tcp::socket socket) {
		if (error == net::error::operation_aborted || shared->stopping) return;
		if (!error) {
			if (shared->open.load() >= shared->options.limits.max_connections) {
				beast::error_code ignored;
				socket.close(ignored);
			} else {
				shared->open.fetch_add(1);
				auto session = std::make_shared<Session>(std::move(socket), shared, io);
				{
					std::lock_guard lock(shared->sessions_mutex);
					auto& list = shared->sessions;
					list.erase(std::remove_if(list.begin(), list.end(),
								   [](const std::weak_ptr<Session>& w) { return w.expired(); }),
						list.end());
					list.push_back(session);
				}
				session->start();
			}
		}
		accept();
	});
}

WsHttpServer::WsHttpServer(lapilli::http::ServerOptions options, Handler handler, WsServerDeps deps) {
	if (!handler) throw lapilli::http::ServerError("a server needs a handler");
	if (!deps.sessions) throw lapilli::http::ServerError("ws server needs a session repository");
	impl_ = std::make_shared<Impl>(std::move(options), std::move(handler), std::move(deps));
}

WsHttpServer::~WsHttpServer() {
	stop();
	wait();
	beast::error_code ignored;
	impl_->acceptor.close(ignored);
	if (impl_->signals) impl_->signals->cancel(ignored);
	std::vector<std::shared_ptr<Session>> live;
	{
		std::lock_guard lock(impl_->shared->sessions_mutex);
		for (auto& weak : impl_->shared->sessions)
			if (auto session = weak.lock()) live.push_back(std::move(session));
		impl_->shared->sessions.clear();
	}
	for (const auto& session : live) session->abort();
	live.clear();
	impl_->io->restart();
	impl_->io->run();
}

std::uint16_t WsHttpServer::listen() {
	const auto& options = impl_->shared->options;
	beast::error_code error;
	const auto address = net::ip::make_address(options.host, error);
	if (error) throw lapilli::http::ServerError("invalid host " + options.host);
	const tcp::endpoint endpoint(address, options.port);
	auto& acceptor = impl_->acceptor;
	acceptor.open(endpoint.protocol(), error);
	if (!error) acceptor.set_option(net::socket_base::reuse_address(true), error);
	if (!error) acceptor.bind(endpoint, error);
	if (!error) acceptor.listen(net::socket_base::max_listen_connections, error);
	if (error) {
		beast::error_code ignored;
		acceptor.close(ignored);
		throw lapilli::http::ServerError(
			"cannot listen on " + options.host + ":" + std::to_string(options.port) + ": " + error.message());
	}
	impl_->bound = acceptor.local_endpoint().port();
	impl_->accept();
	return impl_->bound;
}

void WsHttpServer::stop_on_signals() {
	impl_->signals.emplace(*impl_->io, SIGINT, SIGTERM);
	impl_->signals->async_wait([impl = impl_.get()](beast::error_code error, int) {
		if (!error) impl->halt();
	});
}

void WsHttpServer::run() {
	if (!impl_->acceptor.is_open()) throw lapilli::http::ServerError("listen() first");
	std::vector<std::thread> extra;
	const auto io = impl_->io;
	for (unsigned i = 1; i < std::max(1u, impl_->shared->options.threads); ++i)
		extra.emplace_back([io] { io->run(); });
	io->run();
	for (auto& thread : extra) thread.join();
}

void WsHttpServer::start() {
	if (!impl_->acceptor.is_open()) throw lapilli::http::ServerError("listen() first");
	std::lock_guard lock(impl_->threads_mutex);
	const auto io = impl_->io;
	for (unsigned i = 0; i < std::max(1u, impl_->shared->options.threads); ++i)
		impl_->threads.emplace_back([io] { io->run(); });
}

void WsHttpServer::stop() { impl_->halt(); }

void WsHttpServer::wait() {
	std::vector<std::thread> threads;
	{
		std::lock_guard lock(impl_->threads_mutex);
		threads.swap(impl_->threads);
	}
	for (auto& thread : threads) {
		if (thread.get_id() == std::this_thread::get_id())
			thread.detach();
		else if (thread.joinable())
			thread.join();
	}
}

std::uint16_t WsHttpServer::port() const noexcept { return impl_->bound; }
std::size_t WsHttpServer::ws_connections() const noexcept { return impl_->shared->ws_open.load(); }

} // namespace concordia::http
