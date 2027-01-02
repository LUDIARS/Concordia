// Domain: web-access
#include "web_sso/project_channel.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/tls.hpp>
#include <lapilli/url.hpp>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <type_traits>

namespace concordia::web_sso {

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;
using lapilli::Json;

namespace {

constexpr std::int64_t kTokenMarginSeconds = 60;
constexpr std::int64_t kTokenRetrySeconds = 60;
//Cernere が言う期限の上限 (1 年)。桁の外れた値で時刻の足し算があふれないようにする
constexpr double kMaxTokenSeconds = 31536000.0;

std::int64_t now_seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

//接続 1 本 (平文か TLS か)。操作はすべて I/O の糸の上で行う
class Connection {
public:
	virtual ~Connection() = default;
	virtual void send(std::string text) = 0;
	virtual void close() = 0;
	[[nodiscard]] virtual bool is_open() const = 0;
};

struct Target {
	std::string operator_protocol;
	bool tls = false;
	std::string host;       //接続先 (IPv6 は括弧なし)
	std::string port;
	std::string host_header; //handshake の Host
	std::string path;       //"/ws/project?token=..."
};

template <class NextLayer>
class WsConnection final : public Connection, public std::enable_shared_from_this<WsConnection<NextLayer>> {
public:
	using Stream = websocket::stream<NextLayer>;
	using Callback = std::function<void(beast::error_code)>;

	template <class... Args>
		requires std::constructible_from<Stream, Args...>
	WsConnection(net::io_context& ioc, Target target, std::function<void(std::string)> on_message, std::function<void(const Connection*)> on_closed,
		Args&&... args)
		: ioc_(ioc), resolver_(net::make_strand(ioc)), ws_(std::forward<Args>(args)...), target_(std::move(target)),
		  on_message_(std::move(on_message)), on_closed_(std::move(on_closed)) {}

	void start(std::chrono::milliseconds timeout, Callback done) {
		done_ = std::move(done);
		net::post(ioc_, [self = this->shared_from_this(), timeout] {
			beast::get_lowest_layer(self->ws_).expires_after(timeout);
			self->resolver_.async_resolve(self->target_.host, self->target_.port,
				[self](beast::error_code ec, tcp::resolver::results_type results) {
					if (ec) return self->finish_start(ec);
					beast::get_lowest_layer(self->ws_).async_connect(results,
						[self](beast::error_code ec2, const tcp::endpoint&) { self->on_connect(ec2); });
				});
		});
	}

	void send(std::string text) override {
		net::post(ioc_, [self = this->shared_from_this(), text = std::move(text)]() mutable {
			if (!self->open_) return;
			self->outbox_.push_back(std::move(text));
			if (self->outbox_.size() == 1) self->write_next();
		});
	}

	void close() override {
		net::post(ioc_, [self = this->shared_from_this()] {
			beast::error_code ignored;
			beast::get_lowest_layer(self->ws_).socket().shutdown(tcp::socket::shutdown_both, ignored);
			beast::get_lowest_layer(self->ws_).close();
		});
	}

	[[nodiscard]] bool is_open() const override { return open_; }

private:
	void on_connect(beast::error_code ec) {
		if (ec) return finish_start(ec);
		if constexpr (std::is_same_v<NextLayer, beast::ssl_stream<beast::tcp_stream>>) {
			auto& tls = ws_.next_layer();
			if (!lapilli::http::set_server_name(tls.native_handle(), target_.host)) {
				return finish_start(net::error::make_error_code(net::error::invalid_argument));
			}
			tls.set_verify_mode(ssl::verify_peer);
			tls.set_verify_callback(ssl::host_name_verification(target_.host));
			tls.async_handshake(ssl::stream_base::client, [self = this->shared_from_this()](beast::error_code ec2) {
				if (ec2) return self->finish_start(ec2);
				self->handshake();
			});
		} else {
			handshake();
		}
	}

	void handshake() {
		if (!target_.operator_protocol.empty()) {
			ws_.set_option(websocket::stream_base::decorator([protocol=std::move(target_.operator_protocol)](websocket::request_type& req) {
				req.set(beast::http::field::sec_websocket_protocol, protocol);
			}));
			check_protocol_ = true;
		}
		ws_.async_handshake(response_, target_.host_header, target_.path, [self = this->shared_from_this()](beast::error_code ec) {
			if (ec) return self->finish_start(ec);
			if (self->check_protocol_ && self->response_[beast::http::field::sec_websocket_protocol] != "bearer")
				return self->finish_start(net::error::make_error_code(net::error::access_denied));
			beast::get_lowest_layer(self->ws_).expires_never();
			self->ws_.set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
			self->ws_.read_message_max(1u << 20);
			self->ws_.text(true);
			self->open_ = true;
			self->finish_start({});
			self->read_next();
		});
	}

	void finish_start(beast::error_code ec) {
		if (done_) {
			auto done = std::move(done_);
			done_ = nullptr;
			done(ec);
		}
	}

	void read_next() {
		ws_.async_read(buffer_, [self = this->shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return self->closed();
			std::string text = beast::buffers_to_string(self->buffer_.data());
			self->buffer_.consume(self->buffer_.size());
			self->on_message_(std::move(text));
			self->read_next();
		});
	}

	void write_next() {
		ws_.async_write(net::buffer(outbox_.front()), [self = this->shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return self->closed();
			self->outbox_.pop_front();
			if (self->open_ && !self->outbox_.empty()) self->write_next();
		});
	}

	void closed() {
		if (!open_) return;
		open_ = false;
		//先頭は async_write が本文を借りているので、終わりの handler が外すまで残す
		while (outbox_.size() > 1) outbox_.pop_back();
		beast::get_lowest_layer(ws_).close();
		on_closed_(this);
	}

	net::io_context& ioc_;
	tcp::resolver resolver_;
	Stream ws_;
	websocket::response_type response_;
	bool check_protocol_ = false;
	Target target_;
	std::function<void(std::string)> on_message_;
	std::function<void(const Connection*)> on_closed_;
	Callback done_;
	beast::flat_buffer buffer_;
	std::deque<std::string> outbox_;
	std::atomic<bool> open_{false};
};

//Cernere の error は、断られた (資格が違う) のか、今は答えられない (DB の障害、混雑) のかで扱いが違う。後のほうでログインを捨てない。
//新しい Cernere は error に {code, retryable} を載せる。載せない版は、障害のときの決まった文だけで見分ける
bool is_temporary_failure(const Json& msg, const std::string& message) {
	const auto found = msg.find("error");
	if (found != msg.end() && found->is_object()) {
		const auto retryable = found->find("retryable");
		return retryable != found->end() && retryable->is_boolean() && retryable->get<bool>();
	}
	return message == "Enterprise session is temporarily unavailable";
}

struct Outcome {
	enum class Kind { Ok, Rejected, Unavailable } kind = Kind::Ok;
	Json payload;
	std::string message;
};

} // namespace

struct CernereProjectChannel::Impl {
	ProjectChannelOptions options;
	net::io_context ioc;
	net::executor_work_guard<net::io_context::executor_type> work{ioc.get_executor()};
	ssl::context tls{ssl::context::tls_client};
	std::thread thread;

	std::mutex connect_mutex; //接続を作るのは同時に 1 つ
	std::mutex mutex;
	std::optional<std::pair<std::string, std::int64_t>> token; //値と期限 (秒)
	std::int64_t token_taken = 0;
	std::shared_ptr<Connection> connection;
	bool opened_once = false;
	std::map<std::string, std::shared_ptr<std::promise<Outcome>>> pending;
	bool closed = false;

	explicit Impl(ProjectChannelOptions opts) : options(std::move(opts)) {
		lapilli::http::configure_client_tls(tls.native_handle());
		if (!options.fetch) {
			options.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::try_fetch(request); };
		}
		thread = std::thread([this] { ioc.run(); });
	}

	~Impl() {
		shutdown();
		work.reset();
		ioc.stop();
		if (thread.joinable()) thread.join();
	}

	void shutdown() {
		std::shared_ptr<Connection> current;
		{
			std::lock_guard lock(mutex);
			closed = true;
			current = std::move(connection);
		}
		fail_pending("channel closed");
		if (current) current->close();
	}

	void fail_pending(const std::string& message) {
		std::map<std::string, std::shared_ptr<std::promise<Outcome>>> taken;
		{
			std::lock_guard lock(mutex);
			taken.swap(pending);
		}
		for (auto& [id, promise] : taken) promise->set_value(Outcome{Outcome::Kind::Unavailable, nullptr, message});
	}

	std::string project_token() {
		const auto now = now_seconds();
		{
			std::lock_guard lock(mutex);
			if (token && token->second - kTokenMarginSeconds > now) return token->first;
		}
		lapilli::http::ClientRequest request;
		request.method = "POST";
		request.url = options.cernere_url + "/api/auth/login";
		request.headers.emplace_back("content-type", "application/json");
		request.body = lapilli::json::stringify(Json{{"grant_type", "project_credentials"}, {"client_id", options.client_id},
			{"client_secret", options.client_secret}});
		request.connect_timeout = options.timeout;
		request.timeout = options.timeout;
		request.max_body = 1u << 20;
		const auto response = options.fetch(request);
		if (!response) throw CernereUnavailable("Cernere project login unreachable");
		if (response->status == 401) throw CernereCredentialsRefused("Cernere refused the project credentials");
		//資格情報の誤りも 5xx も、公開側から見れば「Cernere で確かめられない」
		if (!response->ok()) throw CernereUnavailable("Cernere project login failed (" + std::to_string(response->status) + ")");
		const auto body = lapilli::json::try_parse(response->body);
		std::string access;
		double expires_in = 3600;
		if (body && body->is_object()) {
			const auto it = body->find("accessToken");
			if (it != body->end() && it->is_string()) access = it->get<std::string>();
			const auto exp = body->find("expiresIn");
			if (exp != body->end() && exp->is_number() && exp->get<double>() > 0) expires_in = exp->get<double>();
		}
		if (access.empty()) throw CernereUnavailable("Cernere project login returned no token");
		std::lock_guard lock(mutex);
		token_taken = now;
		token = std::make_pair(access, now + static_cast<std::int64_t>(std::min(expires_in, kMaxTokenSeconds)));
		return access;
	}

	//持っている token で開けなかった。鍵が作り直されていれば期限まで開けないままなので、次は取り直す。
	//取ったばかりなら残す (Cernere の発行の上限を、つながらない間に使い切らない)
	void forget_old_token() {
		std::lock_guard lock(mutex);
		if (token && now_seconds() - token_taken >= kTokenRetrySeconds) token.reset();
	}

	void on_message(const std::shared_ptr<Connection>& self, const std::string& text) {
		const auto msg = lapilli::json::try_parse(text);
		if (!msg || !msg->is_object()) return;
		const auto type_it = msg->find("type");
		const std::string type = type_it != msg->end() && type_it->is_string() ? type_it->get<std::string>() : "";
		if (type == "ping") {
			Json pong = Json::object();
			pong["type"] = "pong";
			if (msg->contains("ts")) pong["ts"] = msg->at("ts");
			self->send(lapilli::json::stringify(pong));
			return;
		}
		const auto id_it = msg->find("request_id");
		if (id_it == msg->end() || !id_it->is_string() || id_it->get<std::string>().empty()) return;
		std::shared_ptr<std::promise<Outcome>> entry;
		{
			std::lock_guard lock(mutex);
			const auto found = pending.find(id_it->get<std::string>());
			if (found == pending.end()) return;
			entry = std::move(found->second);
			pending.erase(found);
		}
		if (type == "module_response") {
			entry->set_value(Outcome{Outcome::Kind::Ok, msg->contains("payload") ? msg->at("payload") : Json(nullptr), ""});
		} else {
			const auto m = msg->find("message");
			const std::string message = m != msg->end() && m->is_string() ? m->get<std::string>() : "Cernere rejected the request";
			entry->set_value(Outcome{is_temporary_failure(*msg, message) ? Outcome::Kind::Unavailable : Outcome::Kind::Rejected, nullptr, message});
		}
	}

	void on_closed(const Connection* conn) {
		{
			std::lock_guard lock(mutex);
			if (connection.get() == conn) connection.reset();
		}
		fail_pending("Cernere project socket closed");
	}

	std::shared_ptr<Connection> open() {
		const std::string token_value = project_token();
		const auto socket_url = project_socket_url(options.cernere_url, options.operator_connection ? std::string{} : token_value);
		const auto parsed = socket_url ? lapilli::url::parse(*socket_url) : std::nullopt;
		if (!parsed) throw CernereUnavailable("Cernere URL is not usable");
		Target target;
		target.tls = parsed->protocol == "wss:";
		target.host = parsed->bare_hostname();
		target.port = std::to_string(parsed->effective_port());
		target.host_header = parsed->host();
		target.path = parsed->pathname + parsed->search;
		if (options.operator_connection) {
			if (token_value.empty() || token_value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.~") != std::string::npos)
				throw CernereRejected("Unusable project credential");
			target.path = "/ws/project";
			target.operator_protocol = "bearer, " + token_value;
		}

		auto holder = std::make_shared<std::weak_ptr<Connection>>();
		auto on_message_cb = [this, holder](std::string text) {
			if (auto self = holder->lock()) on_message(self, text);
		};
		auto on_closed_cb = [this](const Connection* conn) { on_closed(conn); };
		std::shared_ptr<Connection> conn;
		auto started = std::make_shared<std::promise<beast::error_code>>();
		auto future = started->get_future();
		auto done = [started](beast::error_code ec) { started->set_value(ec); };
		if (target.tls) {
			auto c = std::make_shared<WsConnection<beast::ssl_stream<beast::tcp_stream>>>(ioc, target, on_message_cb, on_closed_cb,
				net::make_strand(ioc), tls);
			*holder = c;
			conn = c;
			c->start(options.timeout, done);
		} else {
			auto c = std::make_shared<WsConnection<beast::tcp_stream>>(ioc, target, on_message_cb, on_closed_cb, net::make_strand(ioc));
			*holder = c;
			conn = c;
			c->start(options.timeout, done);
		}
		if (future.wait_for(options.timeout + std::chrono::milliseconds(500)) == std::future_status::timeout) {
			conn->close();
			throw CernereUnavailable("Cernere project socket did not open in time");
		}
		if (future.get()) {
			conn->close();
			forget_old_token();
			throw CernereUnavailable("Cernere project socket failed");
		}
		return conn;
	}

	std::shared_ptr<Connection> connect() {
		std::lock_guard connect_lock(connect_mutex);
		std::shared_ptr<Connection> stale;
		{
			std::lock_guard lock(mutex);
			if (closed) throw CernereUnavailable("channel closed");
			const bool token_ok = token && token->second - kTokenMarginSeconds > now_seconds();
			if (connection && token_ok && connection->is_open()) return connection;
			if (options.operator_connection && opened_once) throw CernereUnavailable("Operator connection ended");
			stale = std::move(connection);
		}
		if (stale) stale->close();
		auto conn = open();
		std::lock_guard lock(mutex);
		if (closed) {
			conn->close();
			throw CernereUnavailable("channel closed");
		}
		connection = conn;
		opened_once = true;
		return conn;
	}
};

CernereProjectChannel::CernereProjectChannel(ProjectChannelOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}

CernereProjectChannel::~CernereProjectChannel() = default;

void CernereProjectChannel::close() { impl_->shutdown(); }

Json CernereProjectChannel::request(const std::string& module, const std::string& action, const Json& payload) {
	{
		std::lock_guard lock(impl_->mutex);
		if (impl_->closed) throw CernereUnavailable("channel closed");
	}
	if (impl_->options.operator_connection && (module != "operator" || (action != "login" && action != "verify" && action != "logout" && action != "join_begin" && action != "join_consume")))
		throw CernereRejected("Unsupported operator request");
	auto conn = impl_->connect();
	const std::string request_id = lapilli::crypto::random_hex(16);
	auto promise = std::make_shared<std::promise<Outcome>>();
	auto future = promise->get_future();
	{
		std::lock_guard lock(impl_->mutex);
		impl_->pending[request_id] = promise;
	}
	Json message = Json::object();
	message["type"] = "module_request";
	message["request_id"] = request_id;
	message["module"] = module;
	message["action"] = action;
	message["payload"] = payload;
	conn->send(lapilli::json::stringify(message));
	if (future.wait_for(impl_->options.timeout) == std::future_status::timeout) {
		std::lock_guard lock(impl_->mutex);
		impl_->pending.erase(request_id);
		throw CernereUnavailable("Cernere did not answer in time");
	}
	auto outcome = future.get();
	if (outcome.kind == Outcome::Kind::Rejected) throw CernereRejected(outcome.message);
	if (outcome.kind == Outcome::Kind::Unavailable) throw CernereUnavailable(outcome.message);
	return std::move(outcome.payload);
}

std::optional<std::string> project_socket_url(const std::string& cernere_url, const std::string& token) {
	const auto base = lapilli::url::parse(cernere_url);
	if (!base || (base->protocol != "http:" && base->protocol != "https:")) return std::nullopt;
	std::string scheme = base->protocol == "https:" ? "wss://" : "ws://";
	return scheme + base->host() + "/ws/project?" + lapilli::url::serialize_query({{"token", token}});
}

} // namespace concordia::web_sso
