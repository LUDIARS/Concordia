// Domain: chat-platforms
#include "slack/socket_mode.hpp"

#include "notify/ws_link.hpp"

#include <lapilli/url.hpp>

#include <atomic>
#include <thread>

namespace concordia::slack {

namespace ws = concordia::notify::ws;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;

namespace {

constexpr const char* kUserAgent = "concordia-slack";

//open_url が確かめた URL を Beast の宛先にする (wss か ws://127.0.0.1 だけ)
std::optional<ws::Target> parse_target(const std::string& url) {
	const auto parsed = lapilli::url::parse(url);
	if (!parsed) return std::nullopt;
	ws::Target target;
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

} // namespace

struct SlackSocket::Impl {
	SlackSocketOptions options;
	net::io_context ioc;
	std::optional<net::executor_work_guard<net::io_context::executor_type>> work;
	ssl::context tls{ssl::context::tls_client};
	std::thread thread;
	net::steady_timer retry{ioc};
	net::steady_timer hello_wait{ioc};
	SocketModeSession session;
	std::shared_ptr<ws::Link> link;
	std::uint64_t generation = 0;
	std::chrono::milliseconds backoff{1000};
	bool stopped = false;
	bool fatal = false;
	std::atomic<bool> is_connected{false};

	explicit Impl(SlackSocketOptions opts) : options(std::move(opts)), session(static_cast<bool>(options.on_event)) {
		lapilli::http::configure_client_tls(tls.native_handle());
		if (!options.warn) options.warn = [](const std::string&) {};
		backoff = options.min_backoff;
	}

	void warn(const std::string& message) { options.warn("slack socket mode: " + message); }

	void connect() {
		if (stopped || fatal) return;
		std::string why;
		std::optional<std::string> url;
		try {
			url = options.open_url ? options.open_url(&why) : std::nullopt;
		} catch (const std::exception&) {
			why = "open failed";
		}
		if (stopped) return;
		if (!url) return schedule_retry(false, "cannot open a connection (" + (why.empty() ? std::string("no url") : why) + ")");
		const auto target = parse_target(*url);
		if (!target) return schedule_retry(false, "the socket url is not usable");
		const auto gen = ++generation;
		session.opened();
		ws::LinkEvents events;
		events.opened = [this, gen](bool ok, const std::string& reason) {
			if (gen != generation) return;
			if (!ok) return schedule_retry(false, "connect failed (" + reason + ")");
			//hello が来るまで数える
			hello_wait.expires_after(options.hello_timeout);
			hello_wait.async_wait([this, gen](beast::error_code ec) {
				if (ec || gen != generation || session.got_hello()) return;
				schedule_retry(false, "no hello");
			});
		};
		events.text = [this, gen](std::string text) {
			if (gen != generation) return;
			apply(session.on_text(text));
		};
		events.closed = [this, gen](int code) {
			if (gen != generation) return;
			apply(session.on_closed(code));
		};
		ws::LinkOptions link_options;
		link_options.user_agent = kUserAgent;
		websocket::stream_base::timeout timeout = websocket::stream_base::timeout::suggested(beast::role_type::client);
		timeout.idle_timeout = options.idle_timeout;
		timeout.keep_alive_pings = true;
		link_options.timeout = timeout;
		link_options.read_message_max = 4u << 20;
		link = ws::open_link(ioc, tls, *target, std::move(events), std::move(link_options), options.connect_timeout);
	}

	void drop_link() {
		++generation;
		hello_wait.cancel();
		is_connected = false;
		if (link) {
			link->close();
			link.reset();
		}
	}

	void schedule_retry(bool immediate, const std::string& reason) {
		drop_link();
		if (stopped || fatal) return;
		std::chrono::milliseconds delay{0};
		if (!immediate) {
			delay = backoff;
			backoff = std::min(backoff * 2, std::chrono::milliseconds(60000));
		}
		warn(reason + "; reconnecting in " + std::to_string(delay.count()) + " ms");
		retry.expires_after(delay);
		retry.async_wait([this](beast::error_code ec) {
			if (ec) return;
			connect();
		});
	}

	void apply(const SocketEffects& effects) {
		for (const auto& frame : effects.send) {
			if (link) link->send(frame);
		}
		if (effects.hello) {
			is_connected = true;
			backoff = options.min_backoff;
			hello_wait.cancel();
		}
		for (const auto& slash : effects.slash) {
			if (!options.on_slash) {
				if (link) link->send(ack_frame(slash.envelope_id));
				continue;
			}
			try {
				options.on_slash(slash);
			} catch (const std::exception&) {
				warn("slash handler failed");
			}
		}
		for (const auto& event : effects.events) {
			try {
				options.on_event(event);
			} catch (const std::exception&) {
				warn("event handler failed");
			}
		}
		if (effects.fatal) {
			fatal = true;
			drop_link();
			warn(effects.reason);
			return;
		}
		if (effects.reconnect) schedule_retry(effects.immediate, effects.reason);
	}
};

SlackSocket::SlackSocket(SlackSocketOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}

SlackSocket::~SlackSocket() { stop(); }

void SlackSocket::start() {
	if (impl_->thread.joinable()) return;
	impl_->work.emplace(impl_->ioc.get_executor());
	net::post(impl_->ioc, [impl = impl_.get()] { impl->connect(); });
	impl_->thread = std::thread([impl = impl_.get()] { impl->ioc.run(); });
}

void SlackSocket::stop() {
	if (!impl_->thread.joinable()) return;
	net::post(impl_->ioc, [impl = impl_.get()] {
		impl->stopped = true;
		impl->retry.cancel();
		impl->drop_link();
		impl->work.reset();
	});
	impl_->thread.join();
}

void SlackSocket::ack(const std::string& envelope_id, const std::optional<lapilli::Json>& payload) {
	net::post(impl_->ioc, [impl = impl_.get(), frame = ack_frame(envelope_id, payload)]() mutable {
		if (impl->stopped || !impl->link) return;
		impl->link->send(std::move(frame));
	});
}

bool SlackSocket::connected() const { return impl_->is_connected; }

} // namespace concordia::slack
