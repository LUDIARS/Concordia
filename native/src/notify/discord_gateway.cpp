#include "notify/discord_gateway.hpp"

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
#include <deque>
#include <mutex>
#include <random>
#include <thread>
#include <type_traits>

namespace concordia::notify {

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;

namespace {

struct Target {
	std::string host;
	std::string port;
	std::string host_header;
	std::string path;
	bool tls = true;
};

std::optional<Target> parse_target(const std::string& url) {
	const auto parsed = lapilli::url::parse(url);
	if (!parsed) return std::nullopt;
	Target target;
	if (parsed->protocol == "wss:") target.tls = true;
	else if (parsed->protocol == "ws:" && parsed->bare_hostname() == "127.0.0.1") target.tls = false;
	else return std::nullopt;
	target.host = parsed->bare_hostname();
	target.port = std::to_string(parsed->effective_port());
	target.host_header = parsed->host();
	target.path = parsed->pathname.empty() ? "/" : parsed->pathname;
	target.path += parsed->search;
	return target;
}

//繋ぎ直し先 (resume_gateway_url) には版と形を足す (Discord の求め)
std::string with_version(std::string url) {
	if (url.find('?') == std::string::npos) {
		if (url.back() != '/') url += "/";
		url += "?v=10&encoding=json";
	}
	return url;
}

class Link {
public:
	virtual ~Link() = default;
	virtual void send(std::string text) = 0;
	virtual void close() = 0;
};

struct LinkEvents {
	std::function<void(bool ok, const std::string& why)> opened;	//why は失敗の段と理由 (URL やトークンは含まない)
	std::function<void(std::string)> text;
	std::function<void(int close_code)> closed;
};

template <class NextLayer>
class WsLink final : public Link, public std::enable_shared_from_this<WsLink<NextLayer>> {
public:
	template <class... Args>
	WsLink(net::io_context& ioc, Target target, LinkEvents events, Args&&... args)
		: resolver_(ioc), ws_(std::forward<Args>(args)...), target_(std::move(target)), events_(std::move(events)) {}

	void start(std::chrono::milliseconds timeout) {
		beast::get_lowest_layer(ws_).expires_after(timeout);
		resolver_.async_resolve(target_.host, target_.port, [self = this->shared_from_this()](beast::error_code ec, tcp::resolver::results_type results) {
			if (ec || self->closing_) return self->fail_open("resolve", ec);
			beast::get_lowest_layer(self->ws_).async_connect(results, [self](beast::error_code ec2, const tcp::endpoint&) {
				if (ec2 || self->closing_) return self->fail_open("tcp", ec2);
				self->on_connect();
			});
		});
	}

	void send(std::string text) override {
		if (!open_) return;
		outbox_.push_back(std::move(text));
		if (outbox_.size() == 1) write_next();
	}

	//TCP ごと閉じる。1000 / 1001 で閉じないので、Discord は session を残す (続きから繋げる)
	void close() override {
		if (closing_) return;
		closing_ = true;
		open_ = false;
		outbox_.clear();
		resolver_.cancel();
		beast::error_code ignored;
		beast::get_lowest_layer(ws_).socket().shutdown(tcp::socket::shutdown_both, ignored);
		beast::get_lowest_layer(ws_).close();
	}

private:
	void on_connect() {
		if constexpr (std::is_same_v<NextLayer, beast::ssl_stream<beast::tcp_stream>>) {
			auto& tls = ws_.next_layer();
			if (!lapilli::http::set_server_name(tls.native_handle(), target_.host)) return fail_open("tls sni", {});
			tls.set_verify_mode(ssl::verify_peer);
			tls.set_verify_callback(ssl::host_name_verification(target_.host));
			tls.async_handshake(ssl::stream_base::client, [self = this->shared_from_this()](beast::error_code ec) {
				if (ec || self->closing_) return self->fail_open("tls", ec);
				self->handshake();
			});
		} else {
			handshake();
		}
	}

	void handshake() {
		ws_.set_option(websocket::stream_base::decorator([](websocket::request_type& request) {
			request.set(beast::http::field::user_agent, "DiscordBot (https://github.com/LUDIARS/Concordia, 1)");
		}));
		ws_.async_handshake(target_.host_header, target_.path, [self = this->shared_from_this()](beast::error_code ec) {
			if (ec || self->closing_) return self->fail_open("websocket handshake", ec);
			beast::get_lowest_layer(self->ws_).expires_never();
			self->ws_.set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
			self->ws_.read_message_max(16u << 20);
			self->ws_.text(true);
			self->open_ = true;
			self->events_.opened(true, {});
			self->read_next();
		});
	}

	void fail_open(const char* stage, beast::error_code ec) {
		if (reported_) return;
		reported_ = true;
		events_.opened(false, std::string(stage) + (ec ? ": " + ec.message() : std::string()));
	}

	void read_next() {
		ws_.async_read(buffer_, [self = this->shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return self->finish(ec);
			std::string text = beast::buffers_to_string(self->buffer_.data());
			self->buffer_.consume(self->buffer_.size());
			self->events_.text(std::move(text));
			self->read_next();
		});
	}

	void write_next() {
		ws_.async_write(net::buffer(outbox_.front()), [self = this->shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return;	//読み側で閉じたことを知る
			self->outbox_.pop_front();
			if (!self->outbox_.empty()) self->write_next();
		});
	}

	void finish(beast::error_code ec) {
		if (reported_) return;
		reported_ = true;
		open_ = false;
		outbox_.clear();
		int code = 0;
		if (ec == websocket::error::closed) code = static_cast<int>(ws_.reason().code);
		beast::error_code ignored;
		beast::get_lowest_layer(ws_).socket().close(ignored);
		events_.closed(code);
	}

	tcp::resolver resolver_;
	websocket::stream<NextLayer> ws_;
	Target target_;
	LinkEvents events_;
	beast::flat_buffer buffer_;
	std::deque<std::string> outbox_;
	bool open_ = false;
	bool closing_ = false;
	bool reported_ = false;
};

double random_jitter() {
	static thread_local std::mt19937_64 engine{std::random_device{}()};
	return std::uniform_real_distribution<double>(0.0, 1.0)(engine);
}

} // namespace

bool usable_gateway_url(const std::string& url) { return parse_target(url).has_value(); }

struct DiscordGateway::Impl {
	DiscordGatewayOptions options;
	net::io_context ioc;
	std::optional<net::executor_work_guard<net::io_context::executor_type>> work;
	ssl::context tls{ssl::context::tls_client};
	std::thread thread;
	net::steady_timer heartbeat{ioc};
	net::steady_timer retry{ioc};
	std::unique_ptr<GatewaySession> session;
	std::shared_ptr<Link> link;
	std::uint64_t generation = 0;
	std::chrono::milliseconds interval{0};
	std::chrono::milliseconds backoff{1000};
	bool stopped = false;
	bool fatal = false;
	std::atomic<bool> is_ready{false};
	mutable std::mutex ids_mutex;
	std::optional<std::string> application;
	std::optional<std::string> bot_user;

	explicit Impl(DiscordGatewayOptions opts) : options(std::move(opts)) {
		lapilli::http::configure_client_tls(tls.native_handle());
		if (!options.jitter) options.jitter = random_jitter;
		if (!options.warn) options.warn = [](const std::string&) {};
		session = std::make_unique<GatewaySession>(options.token, options.intents, options.jitter());
	}

	void warn(const std::string& message) { options.warn("discord gateway: " + message); }

	void connect() {
		if (stopped || fatal) return;
		const auto resume = session->resume_url();
		const std::string url = resume ? with_version(*resume) : options.url;
		auto target = parse_target(url);
		if (!target && resume) {
			//繋ぎ直し先が使えない形なら、最初の URL から続きを頼む
			target = parse_target(options.url);
		}
		if (!target) {
			fatal = true;
			warn("gateway url is not usable");
			return;
		}
		const auto gen = ++generation;
		LinkEvents events;
		events.opened = [this, gen](bool ok, const std::string& why) {
			if (gen != generation) return;
			if (!ok) return schedule_retry(GatewayReconnect{session->can_resume(), std::chrono::milliseconds(0)}, "connect failed (" + why + ")");
			session->opened();
		};
		events.text = [this, gen](std::string text) {
			if (gen != generation) return;
			apply(session->on_text(text));
		};
		events.closed = [this, gen](int code) {
			if (gen != generation) return;
			apply(session->on_closed(code));
		};
		if (target->tls) {
			auto l = std::make_shared<WsLink<beast::ssl_stream<beast::tcp_stream>>>(ioc, *target, std::move(events), ioc, tls);
			link = l;
			l->start(options.connect_timeout);
		} else {
			auto l = std::make_shared<WsLink<beast::tcp_stream>>(ioc, *target, std::move(events), ioc);
			link = l;
			l->start(options.connect_timeout);
		}
	}

	void drop_link() {
		++generation;
		heartbeat.cancel();
		is_ready = false;
		if (link) {
			link->close();
			link.reset();
		}
	}

	void schedule_retry(const GatewayReconnect& reconnect, const std::string& reason) {
		drop_link();
		if (stopped || fatal) return;
		if (!reconnect.resume) session->forget_session();
		auto delay = std::max(reconnect.delay, backoff);
		backoff = std::min(backoff * 2, std::chrono::milliseconds(60000));
		warn(reason + "; reconnecting in " + std::to_string(delay.count()) + " ms" + (reconnect.resume ? " (resume)" : ""));
		retry.expires_after(delay);
		retry.async_wait([this](beast::error_code ec) {
			if (ec) return;
			connect();
		});
	}

	void beat(std::uint64_t gen, std::chrono::milliseconds wait) {
		heartbeat.expires_after(wait);
		heartbeat.async_wait([this, gen](beast::error_code ec) {
			if (ec || gen != generation) return;
			apply(session->on_heartbeat_due());
			if (gen == generation) beat(gen, interval);
		});
	}

	void apply(const GatewayEffects& effects) {
		const auto gen = generation;
		for (const auto& frame : effects.send) {
			if (link) link->send(frame);
		}
		if (effects.heartbeat_interval) {
			interval = *effects.heartbeat_interval;
			beat(gen, effects.first_heartbeat.value_or(interval));
		}
		if (effects.ready) {
			is_ready = true;
			backoff = std::chrono::milliseconds(1000);
			const auto app = session->application_id();
			{
				std::lock_guard lock(ids_mutex);
				application = app;
				bot_user = session->bot_user_id();
			}
			if (app && options.on_ready) options.on_ready(*app);
		}
		for (const auto& dispatch : effects.dispatch) {
			if (!options.on_dispatch) continue;
			try {
				options.on_dispatch(dispatch);
			} catch (const std::exception& error) {
				warn(std::string("dispatch handler failed: ") + error.what());
			}
		}
		if (effects.fatal) {
			fatal = true;
			drop_link();
			warn(effects.reason);
			return;
		}
		if (effects.reconnect) {
			//READY の後の切断は、待ちを戻してから繋ぎ直す
			if (is_ready) backoff = std::chrono::milliseconds(1000);
			schedule_retry(*effects.reconnect, effects.reason);
		}
	}
};

DiscordGateway::DiscordGateway(DiscordGatewayOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}

DiscordGateway::~DiscordGateway() { stop(); }

void DiscordGateway::start() {
	if (impl_->thread.joinable()) return;
	impl_->work.emplace(impl_->ioc.get_executor());
	net::post(impl_->ioc, [impl = impl_.get()] { impl->connect(); });
	impl_->thread = std::thread([impl = impl_.get()] { impl->ioc.run(); });
}

void DiscordGateway::stop() {
	if (!impl_->thread.joinable()) return;
	net::post(impl_->ioc, [impl = impl_.get()] {
		impl->stopped = true;
		impl->retry.cancel();
		impl->drop_link();
		impl->work.reset();
	});
	impl_->thread.join();
}

std::optional<std::string> DiscordGateway::application_id() const {
	std::lock_guard lock(impl_->ids_mutex);
	return impl_->application;
}

std::optional<std::string> DiscordGateway::bot_user_id() const {
	std::lock_guard lock(impl_->ids_mutex);
	return impl_->bot_user;
}

bool DiscordGateway::ready() const { return impl_->is_ready; }

} // namespace concordia::notify
