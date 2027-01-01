// Domain: federation
#include "federation/listener.hpp"

#include "federation/transport_policy.hpp"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

namespace concordia::federation {

namespace {

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;

//フレーム全体の上限。超えたものは WebSocket の層が 1009 で切る (TS 版 ws の maxPayload と同じ)
constexpr std::size_t kMaxFrameBytes = 64 * 1024;
//認証前の上限。hello は site_id とトークンと版だけなので 8KB で足りる
constexpr std::size_t kMaxPreAuthFrameBytes = 8 * 1024;
constexpr int kMaxPendingHandshakes = 64;
constexpr int kMaxPendingHandshakesPerRemote = 4;
constexpr int kMaxPublicPending = 64;	//公開の入り口の、資格を確かめる前の接続
constexpr int kAuthFailureLimit = 5;
constexpr std::chrono::milliseconds kAuthFailureWindow{60000};
constexpr std::chrono::seconds kUpgradeTimeout{10};
constexpr std::chrono::milliseconds kStopGrace{1000};

bool is_task_site_frame(const Frame& frame) {
	return std::holds_alternative<TaskClaimFrame>(frame) || std::holds_alternative<TaskHeartbeatFrame>(frame) ||
		std::holds_alternative<TaskVerdictFrame>(frame) || std::holds_alternative<TaskResultFrame>(frame);
}

bool is_chat_site_frame(const Frame& frame) {
	return std::holds_alternative<ChatSnapshotFrame>(frame) || std::holds_alternative<ChatMessagesFrame>(frame) || std::holds_alternative<ChatAckFrame>(frame) ||
		std::holds_alternative<ChatClosedFrame>(frame) || std::holds_alternative<ChatOpenedFrame>(frame);
}

struct AuthFailure {
	int count = 0;
	std::chrono::steady_clock::time_point window_start;
};

} // namespace

struct Session;

struct FederationListener::Impl {
	ListenerOptions options;
	ListenerDeps deps;
	net::io_context ioc{1};
	tcp::acceptor acceptor{ioc};
	tcp::acceptor public_acceptor{ioc};
	net::steady_timer stop_timer{ioc};
	std::optional<PublicSide> public_side;	//start の後は変えない
	std::uint16_t public_port = 0;
	std::optional<net::executor_work_guard<net::io_context::executor_type>> guard;
	std::thread thread;

	mutable std::mutex mutex;
	bool started = false;
	bool closing = false;
	int pending = 0;
	int public_pending = 0;
	CallerLimits public_failures{5, 5.0 / 60};	//口の糸だけが触る
	CallerLimits public_notes{1, 1.0 / 60};	//同上。断った記録は 1 分に 1 行まで
	std::map<std::string, int> pending_by_remote;
	std::map<std::string, AuthFailure> failures;
	//後に置く: Impl が壊れるとき ioc より先に放す
	std::map<std::string, std::shared_ptr<Session>> sites;
	std::set<std::shared_ptr<Session>> all;

	Impl(ListenerOptions o, ListenerDeps d) : options(std::move(o)), deps(std::move(d)) {}

	void log(const std::string& message) const {
		if (deps.log) deps.log(message);
	}
	void accept(tcp::acceptor& from, bool outside);
	void open(tcp::acceptor& on, const std::string& host, std::uint16_t port);
	void record_failure(const std::string& remote);
	bool rate_limited(const std::string& remote);
	void forget(const std::shared_ptr<Session>& session);
};

struct Session : std::enable_shared_from_this<Session> {
	struct Out {
		std::string text;
		std::optional<websocket::close_reason> close;
	};

	FederationListener::Impl* impl;
	websocket::stream<beast::tcp_stream> ws;
	beast::flat_buffer buffer;
	bhttp::request_parser<bhttp::string_body> parser;
	bhttp::request<bhttp::string_body> upgrade;
	bhttp::response<bhttp::string_body> refusal;
	net::steady_timer hello_timer;
	const bool outside;	//公開の入り口から来た
	std::string remote;
	std::string peer;	//直につないできた番地
	std::string shown_site;	//公開の入り口で、見出しの資格が通った拠点
	std::optional<std::string> site_id;	//認証後 (口の糸だけが触る)
	bool handshake_pending = false;
	bool close_queued = false;
	bool writing = false;
	std::deque<Out> queue;
	std::set<std::string> retired_noticed;
	std::atomic<bool> open{false};

	Session(FederationListener::Impl* owner, tcp::socket socket, bool from_outside)
		: impl(owner), ws(std::move(socket)), hello_timer(owner->ioc), outside(from_outside) {}

	void start() {
		beast::error_code ec;
		const auto endpoint = beast::get_lowest_layer(ws).socket().remote_endpoint(ec);
		remote = ec ? std::string() : endpoint.address().to_string();
		peer = remote;
		if (outside) {
			//入り口の接続は全部同じ番地なので、番地ごとには数えない
			remote = "public entrance";
			std::lock_guard lock(impl->mutex);
			if (impl->public_pending >= kMaxPublicPending) return drop();
			impl->public_pending += 1;
			handshake_pending = true;
		}
		parser.header_limit(8 * 1024);
		parser.body_limit(1024);
		beast::get_lowest_layer(ws).expires_after(kUpgradeTimeout);
		bhttp::async_read(beast::get_lowest_layer(ws), buffer, parser,
			[self = shared_from_this()](beast::error_code error, std::size_t) { self->on_http(error); });
	}

	//まだ何も始めていない接続を捨てる。impl->mutex を持って呼ぶ (片付けは後で、自分の番に行う)
	void drop() {
		beast::error_code ignored;
		beast::get_lowest_layer(ws).socket().close(ignored);
		net::post(impl->ioc, [self = shared_from_this()] { self->finish(); });
	}

	void refuse(bhttp::status status, const char* why, std::int64_t wait_ms = 0) {
		refusal = bhttp::response<bhttp::string_body>(status, upgrade.version());
		refusal.set(bhttp::field::content_type, "application/json");
		if (wait_ms > 0) refusal.set(bhttp::field::retry_after, std::to_string((wait_ms + 999) / 1000));
		refusal.keep_alive(false);
		refusal.body() = std::string(R"({"error":")") + why + "\"}";
		refusal.prepare_payload();
		bhttp::async_write(beast::get_lowest_layer(ws), refusal, [self = shared_from_this()](beast::error_code, std::size_t) {
			beast::error_code ignored;
			beast::get_lowest_layer(self->ws).socket().shutdown(tcp::socket::shutdown_both, ignored);
			self->finish();
		});
	}

	//公開の入り口からの要求。決めた名前だけを受け、ブラウザ (Origin が付く) は相手にしない。通ったら true、だめなら断り終えている
	bool admit_outside() {
		if (upgrade.count(bhttp::field::host) != 1 || upgrade[bhttp::field::host] != impl->public_side->host || upgrade.count(bhttp::field::origin) != 0 || upgrade.target() != "/federation/ws") {
			refuse(bhttp::status::not_found, "not found");
			return false;
		}
		lapilli::http::Headers headers;
		for (const auto& field : upgrade) headers.emplace_back(field.name_string(), field.value());
		const auto caller = entrance_caller(peer, headers);
		if (!caller) {
			note_refused("the entrance did not say who is connecting (cf-connecting-ip)");
			refuse(bhttp::status::forbidden, "not_allowed");
			return false;
		}
		//資格の確かめは 101 の前。値は記録にも答えにも出さない
		constexpr std::string_view kBearer = "Bearer ";
		const std::string_view given = upgrade.count(bhttp::field::authorization) == 1 ? std::string_view(upgrade[bhttp::field::authorization]) : std::string_view();
		const std::string site = upgrade.count("x-concordia-site-id") == 1 ? std::string(upgrade["x-concordia-site-id"]) : std::string();
		bool ok = false;
		try {
			ok = given.starts_with(kBearer) && impl->public_side->verify_token && impl->public_side->verify_token(site, given.substr(kBearer.size()));
		} catch (const std::exception& error) {
			impl->log(std::string("federation credential check failed: ") + error.what());
			refuse(bhttp::status::service_unavailable, "unavailable");
			return false;
		}
		if (!ok) {
			const auto wait = impl->public_failures.take(*caller, steady_ms());
			note_refused("invalid site credentials");
			if (wait > 0) refuse(bhttp::status::too_many_requests, "rate_limited", wait);
			else refuse(bhttp::status::unauthorized, "invalid_credentials");
			return false;
		}
		shown_site = site;
		settle_handshake();
		return true;
	}
	static std::int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	//断った理由。外の人が送った値は書かない
	void note_refused(const std::string& why) {
		if (impl->public_notes.take(why, steady_ms()) == 0) impl->log("federation public entrance refused a connection: " + why + " (logged once a minute)");
	}

	void on_http(beast::error_code ec) {
		if (ec) return finish();
		upgrade = parser.release();
		const std::string target(upgrade.target());
		const std::string path = target.substr(0, target.find('?'));
		//連合の口は WebSocket だけ。HTTP の要求には何も生やさない (/v1 へ通す道の禁止)
		if (!websocket::is_upgrade(upgrade) || path != "/federation/ws") return refuse(bhttp::status::not_found, "federation endpoint is WebSocket only");
		if (outside && !admit_outside()) return;
		beast::get_lowest_layer(ws).expires_never();
		websocket::stream_base::timeout timeout{};
		timeout.handshake_timeout = std::chrono::seconds(10);
		timeout.idle_timeout = impl->options.idle_timeout;
		timeout.keep_alive_pings = true;
		ws.set_option(timeout);
		ws.read_message_max(kMaxFrameBytes);
		ws.async_accept(upgrade, [self = shared_from_this()](beast::error_code error) { self->on_accept(error); });
	}

	void on_accept(beast::error_code ec) {
		if (ec) return finish();
		open = true;
		std::string refused;
		websocket::close_code refused_code = websocket::close_code::policy_error;
		{
			std::lock_guard lock(impl->mutex);
			if (impl->closing) {
				refused = "hq shutting down";
				refused_code = websocket::close_code::going_away;
			} else if (outside) {
				//数は start で数え、資格が通った所で戻した
			} else if (!impl->options.allow_any_remote && !is_allowed_federation_remote(remote)) {
				//CC-FED-T2: 平文 ws を許すのは tailnet の内側だけなので、それ以外の接続元は hello の前に切る
				refused = "remote not allowed";
			} else if (impl->rate_limited(remote)) {
				refused = "rate limited";
			} else {
				int& remote_pending = impl->pending_by_remote[remote];
				if (impl->pending >= kMaxPendingHandshakes || remote_pending >= kMaxPendingHandshakesPerRemote) {
					if (remote_pending == 0) impl->pending_by_remote.erase(remote);
					refused = "try again later";
					refused_code = websocket::close_code::try_again_later;
				} else {
					impl->pending += 1;
					remote_pending += 1;
					handshake_pending = true;
				}
			}
		}
		if (!refused.empty()) {
			impl->log("federation connection rejected: " + refused + " (remote " + remote + ")");
			close(refused_code, refused);
			do_read();
			return;
		}
		hello_timer.expires_after(impl->options.hello_timeout);
		hello_timer.async_wait([self = shared_from_this()](beast::error_code error) {
			if (error || self->site_id || self->close_queued) return;
			self->send_error(ErrorCode::AuthFailed, "hello timeout");
			self->close(websocket::close_code::policy_error, "hello timeout");
		});
		do_read();
	}

	void do_read() {
		ws.async_read(buffer, [self = shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) return self->finish();
			std::string text = beast::buffers_to_string(self->buffer.data());
			self->buffer.consume(self->buffer.size());
			try {
				self->handle(text);
			} catch (const std::exception& error) {
				//管制の側の失敗 (DB など)。この接続だけを切り、ほかの拠点と待ち受けは続ける。相手はつなぎ直す
				self->impl->log("federation connection failed (remote " + self->remote + (self->site_id ? ", site " + *self->site_id : "") + "): " + error.what());
				self->close(websocket::close_code::internal_error, "internal error");
			}
			self->do_read();
		});
	}

	void settle_handshake() {
		if (!handshake_pending) return;
		handshake_pending = false;
		std::lock_guard lock(impl->mutex);
		if (outside) {
			impl->public_pending -= 1;
			return;
		}
		impl->pending -= 1;
		const auto it = impl->pending_by_remote.find(remote);
		if (it != impl->pending_by_remote.end() && --it->second <= 0) impl->pending_by_remote.erase(it);
	}

	void refuse_before_hello(ErrorCode code, const std::string& message, const std::string& reason) {
		if (!outside) {
			std::lock_guard lock(impl->mutex);
			impl->record_failure(remote);
		}
		send_error(code, message);
		close(websocket::close_code::policy_error, reason);
	}

	void handle(const std::string& text) {
		if (close_queued) return;
		if (!site_id && text.size() > kMaxPreAuthFrameBytes) {
			impl->log("federation frame rejected: too large before hello (remote " + remote + ")");
			refuse_before_hello(ErrorCode::InvalidFrame, "frame too large before hello", "frame too large");
			return;
		}
		auto parsed = parse_frame(text);
		if (!parsed.frame) {
			if (site_id && is_chat_type(parsed.type) && !impl->deps.on_chat_frame) return;	//会話の旗が切
			//監査の記録: 何を拒んだか (値そのものは出さない)
			const std::string reason(name_of(parsed.reason));
			impl->log("federation frame rejected: " + reason + " " + parsed.detail + " (remote " + remote + (site_id ? ", site " + *site_id : "") + ")");
			if (!site_id) {
				refuse_before_hello(parsed.reason == ParseFailure::UnsupportedVersion ? ErrorCode::UnsupportedVersion : ErrorCode::InvalidFrame,
					reason, reason);
			}
			return;
		}
		const Frame& frame = *parsed.frame;
		if (!site_id) return on_hello(frame);

		if (is_task_site_frame(frame)) {
			note_seen();
			try {
				if (impl->deps.on_task_frame) impl->deps.on_task_frame(*site_id, frame);
			} catch (const std::exception& error) {
				impl->log("federation task frame handling failed (site " + *site_id + "): " + error.what());
			}
			return;
		}
		if (is_chat_site_frame(frame)) {
			//短い間隔で届くので、最後に見えた時刻 (DB) は書かない
			if (!impl->deps.on_chat_frame) return;
			try {
				impl->deps.on_chat_frame(*site_id, frame);
			} catch (const std::exception&) {
				//例外の文に本文が入りうるので、種類だけを書く
				impl->log("federation chat frame handling failed (site " + *site_id + ", type " + std::string(frame_type(frame)) + ")");
			}
			return;
		}
		if (const auto* retired = std::get_if<RetiredFrame>(&frame)) {
			//廃止フレーム。保存も転送もしない。記録は拠点 ID と種別だけを 1 接続 1 回
			note_seen();
			if (retired_noticed.insert(retired->type).second) {
				impl->log("federation retired frame received; the site needs to be updated (site " + *site_id + ", type " + retired->type + ")");
			}
			return;
		}
		impl->log("federation frame ignored: " + std::string(frame_type(frame)) + " is not accepted from a site (site " + *site_id + ")");
	}

	//最後に見えた時刻は表示のためだけなので、書けなくてもフレームは処理する
	void note_seen() {
		if (!impl->deps.on_seen) return;
		try {
			impl->deps.on_seen(*site_id);
		} catch (const std::exception& error) {
			impl->log("federation last-seen update failed (site " + *site_id + "): " + error.what());
		}
	}

	void on_hello(const Frame& frame) {
		const auto* hello = std::get_if<HelloFrame>(&frame);
		if (!hello) {
			refuse_before_hello(ErrorCode::AuthFailed, "hello required first", "hello required");
			return;
		}
		const auto& verify = outside ? impl->public_side->verify_token : impl->deps.verify_token;
		const bool ok = (!outside || hello->site_id == shown_site) && verify && verify(hello->site_id, hello->token);
		if (!ok) {
			impl->log("federation auth failed (remote " + remote + ", site " + hello->site_id + ")");
			refuse_before_hello(ErrorCode::AuthFailed, "invalid site credentials", "auth failed");
			return;
		}
		hello_timer.cancel();
		settle_handshake();
		std::shared_ptr<Session> replaced;
		{
			std::lock_guard lock(impl->mutex);
			//正しいトークンを出せた接続元の失敗の記録は捨てる
			impl->failures.erase(remote);
			auto& slot = impl->sites[hello->site_id];
			replaced = slot;
			slot = shared_from_this();
		}
		site_id = hello->site_id;
		if (replaced && replaced.get() != this) {
			//同じ拠点の古い接続は置き換える (拠点の再起動の後の残り)
			replaced->send_error(ErrorCode::Replaced, "a newer connection for this site was established");
			replaced->close(websocket::close_code::normal, "replaced");
		}
		if (impl->deps.on_connected) impl->deps.on_connected(*hello);
		impl->log("federation site connected (site " + *site_id + ", remote " + remote + ")");
		enqueue({serialize_frame(WelcomeFrame{impl->options.hq_version, 0}), std::nullopt});
	}

	void send_error(ErrorCode code, const std::string& message) {
		enqueue({serialize_frame(ErrorFrame{code, message}), std::nullopt});
	}

	void close(websocket::close_code code, const std::string& reason) {
		websocket::close_reason why(code);
		why.reason = reason;
		enqueue({std::string(), why});
	}

	void enqueue(Out out) {
		if (close_queued) return;
		if (out.close) {
			close_queued = true;
			open = false;
		}
		queue.push_back(std::move(out));
		if (!writing) write_next();
	}

	void write_next() {
		if (queue.empty()) {
			writing = false;
			return;
		}
		writing = true;
		auto& front = queue.front();
		if (front.close) {
			ws.async_close(*front.close, [self = shared_from_this()](beast::error_code) {
				self->queue.clear();
				self->writing = false;
			});
			return;
		}
		ws.text(true);
		ws.async_write(net::buffer(front.text), [self = shared_from_this()](beast::error_code ec, std::size_t) {
			if (ec) {
				self->queue.clear();
				self->writing = false;
				return;
			}
			self->queue.pop_front();
			self->write_next();
		});
	}

	//管制が止まる。開いていれば閉じる挨拶を、まだ WebSocket になっていなければ待ちを打ち切る
	void shutdown() {
		hello_timer.cancel();
		if (open) {
			close(websocket::close_code::going_away, "hq shutting down");
		} else {
			beast::get_lowest_layer(ws).cancel();
		}
	}

	//読み取りが終わった (相手が切った・閉じ終えた・誤り)
	void finish() {
		open = false;
		close_queued = true;
		hello_timer.cancel();
		settle_handshake();
		bool detached = false;
		if (site_id) {
			std::lock_guard lock(impl->mutex);
			const auto it = impl->sites.find(*site_id);
			if (it != impl->sites.end() && it->second.get() == this) {
				impl->sites.erase(it);
				detached = true;
			}
		}
		if (detached) {
			try {
				if (impl->deps.on_detached) impl->deps.on_detached(*site_id);
			} catch (const std::exception& error) {
				impl->log("federation detach handling failed (site " + *site_id + "): " + error.what());
			}
			impl->log("federation site disconnected (site " + *site_id + ")");
		}
		impl->forget(shared_from_this());
	}
};

void FederationListener::Impl::accept(tcp::acceptor& from, bool outside) {
	from.async_accept(ioc, [this, &from, outside](beast::error_code ec, tcp::socket socket) {
		if (!ec) {
			auto session = std::make_shared<Session>(this, std::move(socket), outside);
			{
				std::lock_guard lock(mutex);
				all.insert(session);
			}
			session->start();
		}
		if (from.is_open()) accept(from, outside);
	});
}

void FederationListener::Impl::open(tcp::acceptor& on, const std::string& host, std::uint16_t port) {
	tcp::resolver resolver(ioc);
	const auto results = resolver.resolve(host, std::to_string(port), tcp::resolver::passive);
	if (results.empty()) throw std::runtime_error("cannot resolve " + host);
	const tcp::endpoint endpoint = results.begin()->endpoint();
	on.open(endpoint.protocol());
	on.set_option(net::socket_base::reuse_address(true));
	on.bind(endpoint);
	on.listen(net::socket_base::max_listen_connections);
}

void FederationListener::Impl::record_failure(const std::string& remote) {
	const auto now = std::chrono::steady_clock::now();
	auto it = failures.find(remote);
	if (it == failures.end() || now - it->second.window_start > kAuthFailureWindow) {
		failures[remote] = AuthFailure{1, now};
		return;
	}
	it->second.count += 1;
}

bool FederationListener::Impl::rate_limited(const std::string& remote) {
	const auto it = failures.find(remote);
	if (it == failures.end()) return false;
	if (std::chrono::steady_clock::now() - it->second.window_start > kAuthFailureWindow) return false;
	return it->second.count >= kAuthFailureLimit;
}

void FederationListener::Impl::forget(const std::shared_ptr<Session>& session) {
	bool last = false;
	{
		std::lock_guard lock(mutex);
		all.erase(session);
		last = closing && all.empty();
	}
	if (last) stop_timer.cancel();
}

FederationListener::FederationListener(ListenerOptions options, ListenerDeps deps)
	: impl_(std::make_shared<Impl>(std::move(options), std::move(deps))) {}

FederationListener::~FederationListener() { stop(); }

void FederationListener::set_chat_handler(std::function<void(const std::string& site_id, const Frame& frame)> handler) {
	std::lock_guard lock(impl_->mutex);
	if (impl_->started) throw std::logic_error("federation listener: the chat handler must be set before start");
	impl_->deps.on_chat_frame = std::move(handler);
}

void FederationListener::set_public_side(PublicSide side) {
	std::lock_guard lock(impl_->mutex);
	if (impl_->started) throw std::logic_error("federation listener: the public side must be set before start");
	impl_->public_side = std::move(side);
}

std::uint16_t FederationListener::public_port() const { return impl_->public_port; }

std::uint16_t FederationListener::start() {
	auto& impl = *impl_;
	{
		std::lock_guard lock(impl.mutex);
		if (impl.started) throw std::runtime_error("federation listener already started");
		impl.started = true;
	}
	try {
		impl.open(impl.acceptor, impl.options.host, impl.options.port);
		if (impl.public_side) {
			impl.open(impl.public_acceptor, "127.0.0.1", impl.public_side->port);
			impl.public_port = impl.public_acceptor.local_endpoint().port();
		}
	} catch (const std::exception& error) {
		throw std::runtime_error("federation listener: " + std::string(error.what()));
	}
	const auto port = impl.acceptor.local_endpoint().port();
	impl.guard.emplace(net::make_work_guard(impl.ioc));
	impl.accept(impl.acceptor, false);
	if (impl.public_side) impl.accept(impl.public_acceptor, true);
	impl.thread = std::thread([&impl] {
		//接続の中で受け止めきれなかった失敗で、Concordia 全体を落とさない
		for (;;) {
			try {
				impl.ioc.run();
				return;
			} catch (const std::exception& error) {
				impl.log(std::string("federation listener handler failed: ") + error.what());
			}
		}
	});
	return port;
}

bool FederationListener::send(const std::string& site_id, const Frame& frame) {
	std::shared_ptr<Session> session;
	{
		std::lock_guard lock(impl_->mutex);
		const auto it = impl_->sites.find(site_id);
		if (it == impl_->sites.end() || !it->second->open) return false;
		session = it->second;
	}
	net::post(impl_->ioc, [session, text = serialize_frame(frame)]() mutable { session->enqueue({std::move(text), std::nullopt}); });
	return true;
}

void FederationListener::disconnect(const std::string& site_id, ErrorCode code) {
	std::shared_ptr<Session> session;
	{
		std::lock_guard lock(impl_->mutex);
		const auto it = impl_->sites.find(site_id);
		if (it == impl_->sites.end()) return;
		session = it->second;
		impl_->sites.erase(it);
	}
	//close の後は sites から引けなくなるので、切れたことはここで知らせる
	if (impl_->deps.on_detached) impl_->deps.on_detached(site_id);
	impl_->log("federation site disconnected by hq (site " + site_id + ", " + std::string(name_of(code)) + ")");
	net::post(impl_->ioc, [session, code] {
		session->send_error(code, "disconnected by hq");
		session->close(websocket::close_code::normal, std::string(name_of(code)));
	});
}

std::size_t FederationListener::connected_count() const {
	std::lock_guard lock(impl_->mutex);
	return impl_->sites.size();
}

std::vector<std::string> FederationListener::connected_sites() const {
	std::lock_guard lock(impl_->mutex);
	std::vector<std::string> out;
	out.reserve(impl_->sites.size());
	for (const auto& [id, session] : impl_->sites) out.push_back(id);
	return out;
}

void FederationListener::stop() {
	auto& impl = *impl_;
	{
		std::lock_guard lock(impl.mutex);
		if (!impl.started || impl.closing) return;
		impl.closing = true;
	}
	net::post(impl.ioc, [&impl] {
		beast::error_code ignored;
		impl.acceptor.close(ignored);
		impl.public_acceptor.close(ignored);
		std::vector<std::shared_ptr<Session>> sessions;
		{
			std::lock_guard lock(impl.mutex);
			sessions.assign(impl.all.begin(), impl.all.end());
		}
		for (const auto& session : sessions) session->shutdown();
		//閉じる挨拶を待つのは少しだけ。全部閉じれば待たない
		impl.stop_timer.expires_after(sessions.empty() ? std::chrono::milliseconds(0) : kStopGrace);
		impl.stop_timer.async_wait([&impl](beast::error_code) { impl.ioc.stop(); });
	});
	impl.guard.reset();
	if (impl.thread.joinable()) impl.thread.join();
	std::lock_guard lock(impl.mutex);
	impl.sites.clear();
	impl.all.clear();
}

} // namespace concordia::federation
