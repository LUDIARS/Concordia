// Domain: ana-engine
#include "ana/wire/tls_client.hpp"

#include "ana/wire/link.hpp"

#include <boost/asio.hpp>

#include <algorithm>
#include <deque>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_set>
#include <utility>

namespace concordia::ana::wire {

namespace net = boost::asio;
using tcp = net::ip::tcp;
using boost::system::error_code;

namespace {

//待ちを諦めた後に応答がまだ来ていない ID の上限。超えたら接続ごと新しくする
constexpr std::size_t kMaxAbandoned = 256;

struct Call {
	Call(net::io_context& ioc, std::string body) : request(std::move(body)), timer(ioc) {}
	std::string request;
	net::steady_timer timer;
	std::promise<std::expected<TlsClient::Answer, std::string>> promise;
	std::uint32_t id = 0;	//0 はまだ送っていない
};
using CallPtr = std::shared_ptr<Call>;

} // namespace

//mutex は stopping だけを守る。ほかは io の糸だけが触る
struct TlsClient::Impl {
	TlsClientOptions options;
	TlsPeers peers;
	std::optional<net::ssl::context> tls;
	net::io_context ioc{1};
	std::optional<net::executor_work_guard<net::io_context::executor_type>> guard;
	tcp::resolver resolver{ioc};
	net::steady_timer connect_timer{ioc};

	std::mutex mutex;
	bool stopping = false;
	std::once_flag stopped;

	bool connecting = false;
	std::uint64_t generation = 0;
	std::shared_ptr<tcp::socket> socket;	//TCP を張っている間だけ
	std::shared_ptr<Link> link;
	bool ready = false;	//link の handshake が済んだ
	std::uint32_t last_id = 0;
	std::deque<CallPtr> queued;
	std::map<std::uint32_t, CallPtr> waiting;
	std::unordered_set<std::uint32_t> abandoned;

	std::thread thread;	//最後に作り、最初に止める

	explicit Impl(TlsClientOptions o) : options(std::move(o)), peers{options.registry.alpn, options.peer_keys} {}

	static void settle(const CallPtr& call, std::expected<Answer, std::string> result) {
		call->timer.cancel();
		call->promise.set_value(std::move(result));
	}
	void submit(const CallPtr& call, std::chrono::milliseconds wait) {
		if (queued.size() + waiting.size() >= options.max_in_flight) return settle(call, std::unexpected("同時の要求が上限"));
		call->timer.expires_after(wait);
		call->timer.async_wait([this, call](const error_code& ec) {
			if (!ec) expire(call);
		});
		if (last_id == std::numeric_limits<std::uint32_t>::max() && ready) link->close("requestId を使い切った");
		if (ready) return transmit(call);
		queued.push_back(call);
		if (!connecting) connect();
	}
	void transmit(const CallPtr& call) {
		auto bytes = encode_frame({FrameKind::request, ++last_id, std::move(call->request)}, options.registry.max_frame_bytes);
		if (!bytes) return settle(call, std::unexpected(bytes.error().text()));
		call->id = last_id;
		waiting.emplace(call->id, call);
		link->send(std::move(*bytes));
	}
	void expire(const CallPtr& call) {
		//同じ時に応答か切断で片付いていれば、どちらにも残っていない
		const bool was_queued = std::erase(queued, call) > 0;
		const auto found = waiting.find(call->id);
		const bool was_waiting = found != waiting.end() && found->second == call;
		if (!was_queued && !was_waiting) return;
		settle(call, std::unexpected(was_queued ? "接続を待つ間に待ち上限" : "応答が待ち上限までに無い"));
		if (!was_waiting) return;
		waiting.erase(found);
		abandoned.insert(call->id);
		if (abandoned.size() > kMaxAbandoned) link->close("返らない応答が多すぎる");
	}

	void connect() {
		connecting = true;
		const auto mine = ++generation;
		connect_timer.expires_after(options.connect_timeout);
		connect_timer.async_wait([this, mine](const error_code& ec) {
			if (!ec) connect_failed(mine, "待ち上限");
		});
		resolver.async_resolve(options.host, std::to_string(options.port), [this, mine](const error_code& ec, tcp::resolver::results_type found) {
			if (!is_connecting(mine)) return;
			if (ec) return connect_failed(mine, ec.message());
			socket = std::make_shared<tcp::socket>(ioc);
			net::async_connect(*socket, found, [this, mine, keep = socket](const error_code& error, const tcp::endpoint&) {
				if (!is_connecting(mine)) return;
				if (error) return connect_failed(mine, error.message());
				secure(mine);
			});
		});
	}
	[[nodiscard]] bool is_connecting(std::uint64_t mine) const { return connecting && mine == generation; }
	void secure(std::uint64_t mine) {
		error_code ignored;
		socket->set_option(tcp::no_delay(true), ignored);
		link = std::make_shared<Link>(std::move(*socket), *tls, LinkOptions{options.registry.max_frame_bytes, options.ping_interval, options.pong_timeout});
		socket.reset();
		link->handshake(net::ssl::stream_base::client, [this, mine](const error_code& ec) {
			if (!is_connecting(mine)) return;
			if (ec) return connect_failed(mine, "TLS: " + ec.message());
			connecting = false;
			ready = true;
			connect_timer.cancel();
			last_id = 0;
			link->open({.frame = [this](Frame frame) { on_frame(std::move(frame)); }, .closed = [this](const std::string& reason) { on_closed(reason); }});
			for (const auto& call : std::exchange(queued, {})) {
				//送る途中で閉じたら、残りも同じ理由で届いていない
				if (ready) transmit(call);
				else settle(call, std::unexpected("接続が切れた"));
			}
		});
	}
	void connect_failed(std::uint64_t mine, const std::string& reason) {
		if (!is_connecting(mine)) return;
		connecting = false;
		connect_timer.cancel();
		resolver.cancel();
		error_code ignored;
		if (socket) socket->close(ignored);
		socket.reset();
		if (link) link->close(reason);
		link.reset();
		for (const auto& call : std::exchange(queued, {})) settle(call, std::unexpected("接続できない: " + reason));
	}

	void on_frame(Frame frame) {
		if (frame.kind == FrameKind::request) return link->close("相手が要求を送ってきた");
		const auto found = waiting.find(frame.request_id);
		if (found != waiting.end()) {
			const auto call = found->second;
			waiting.erase(found);
			return settle(call, Answer{std::move(frame), generation});
		}
		//待つのをやめた要求の応答は捨てる。それ以外の番号は配置の違反
		if (abandoned.erase(frame.request_id) == 0) link->close("待っていない requestId の応答");
	}
	void on_closed(const std::string& reason) {
		ready = false;
		link.reset();
		abandoned.clear();
		for (const auto& [id, call] : std::exchange(waiting, {})) settle(call, std::unexpected("応答の前に接続が切れた: " + reason));
	}

	void shut_down() {
		connect_failed(generation, "停止した");
		if (link) link->close("停止した");
		guard.reset();
	}
};

TlsClient::TlsClient(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TlsClient::~TlsClient() { stop(); }

Checked<std::unique_ptr<TlsClient>> TlsClient::create(TlsClientOptions options) {
	if (options.host.empty() || options.port == 0) return std::unexpected(ContractError{"host", "宛先が無い"});
	if (options.registry.max_frame_bytes <= kFixedBytes) return std::unexpected(ContractError{"registry", "フレームの上限が無い"});
	auto impl = std::make_unique<Impl>(std::move(options));
	auto context = make_client_context(impl->options.identity, impl->peers);
	if (!context) return std::unexpected(context.error());
	impl->tls.emplace(context->release());
	impl->guard.emplace(impl->ioc.get_executor());
	impl->thread = std::thread([&ioc = impl->ioc] { ioc.run(); });
	return std::unique_ptr<TlsClient>(new TlsClient(std::move(impl)));
}

std::expected<TlsClient::Answer, std::string> TlsClient::call(std::string request, std::chrono::milliseconds wait) {
	if (request.size() > impl_->options.registry.max_frame_bytes - kFixedBytes) return std::unexpected("要求がフレームの上限を超える");
	const auto call = std::make_shared<Call>(impl_->ioc, std::move(request));
	auto answer = call->promise.get_future();
	{
		//止めた後に積むと誰も答えないので、stop と同じ錠の中で積む
		const std::lock_guard lock(impl_->mutex);
		if (impl_->stopping) return std::unexpected("停止した");
		net::post(impl_->ioc, [impl = impl_.get(), call, wait] { impl->submit(call, wait); });
	}
	return answer.get();
}

void TlsClient::drop(std::uint64_t generation) {
	const std::lock_guard lock(impl_->mutex);
	if (impl_->stopping) return;
	net::post(impl_->ioc, [impl = impl_.get(), generation] {
		if (impl->ready && impl->generation == generation) impl->link->close("応答が配置に合わない");
	});
}

void TlsClient::stop() {
	std::call_once(impl_->stopped, [this] {
		{
			const std::lock_guard lock(impl_->mutex);
			impl_->stopping = true;
			net::post(impl_->ioc, [impl = impl_.get()] { impl->shut_down(); });
		}
		impl_->thread.join();
	});
}

} // namespace concordia::ana::wire
