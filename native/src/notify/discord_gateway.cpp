// Domain: chat-platforms
#include "notify/discord_gateway.hpp"

#include "notify/ws_link.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <random>
#include <thread>

namespace concordia::notify {

namespace beast = boost::beast;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;
using ws::Link;
using ws::LinkEvents;
using ws::Target;

namespace {

constexpr const char* kDiscordUserAgent = "DiscordBot (https://github.com/LUDIARS/Concordia, 1)";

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
		ws::LinkOptions link_options;
		link_options.user_agent = kDiscordUserAgent;
		link = ws::open_link(ioc, tls, *target, std::move(events), std::move(link_options), options.connect_timeout);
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
