// Domain: execution-worker
#include "worker/gate_socket.hpp"

#include <lapilli/http/tls.hpp>
#include <lapilli/url.hpp>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <atomic>
#include <concepts>
#include <deque>
#include <future>
#include <thread>
#include <type_traits>
#include <utility>

namespace concordia::worker {

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;

namespace {

constexpr std::chrono::seconds kIdle{50};

struct Place {
	bool tls = false;
	std::string host;	//つなぐ先 (IPv6 は括弧なし)
	std::string port;
	std::string host_header;
	std::string worker;
	std::string token;
};

//接続 1 本。操作はすべて I/O の糸の上で行う
class Line {
public:
	virtual ~Line() = default;
	virtual void start(std::chrono::milliseconds within, std::function<void(bool)> done) = 0;
	virtual void send(std::string text) = 0;
};

template <class Layer>
class BeastLine final : public Line, public std::enable_shared_from_this<BeastLine<Layer>> {
	using Stream = websocket::stream<Layer>;

public:
	template <class... Args>
		requires std::constructible_from<Stream, Args...>
	BeastLine(net::io_context& io, Place place, std::atomic<bool>& open, GateSocket::Events events, Args&&... args)
		: io_(io), resolver_(io), stream_(std::forward<Args>(args)...), place_(std::move(place)), open_(open), events_(std::move(events)) {}

	void start(std::chrono::milliseconds within, std::function<void(bool)> done) override {
		done_ = std::move(done);
		beast::get_lowest_layer(stream_).expires_after(within);
		resolver_.async_resolve(place_.host, place_.port, [self = this->shared_from_this()](beast::error_code error, const tcp::resolver::results_type& found) {
			if (error) return self->started(false);
			beast::get_lowest_layer(self->stream_).async_connect(found, [self](beast::error_code failed, const tcp::endpoint&) { failed ? self->started(false) : self->connected(); });
		});
	}
	void send(std::string text) override {
		net::post(io_, [self = this->shared_from_this(), text = std::move(text)]() mutable {
			if (!self->open_) return;
			self->queue_.push_back(std::move(text));
			if (self->queue_.size() == 1) self->write_next();
		});
	}

private:
	void connected() {
		if constexpr (std::is_same_v<Layer, beast::ssl_stream<beast::tcp_stream>>) {
			auto& tls = stream_.next_layer();
			if (!lapilli::http::set_server_name(tls.native_handle(), place_.host)) return started(false);
			tls.set_verify_mode(ssl::verify_peer);
			tls.set_verify_callback(ssl::host_name_verification(place_.host));
			tls.async_handshake(ssl::stream_base::client, [self = this->shared_from_this()](beast::error_code error) { error ? self->started(false) : self->handshake(); });
		} else {
			handshake();
		}
	}
	void handshake() {
		//WebSocket の時間の見張りに任せるので、下の層の期限は外す
		beast::get_lowest_layer(stream_).expires_never();
		stream_.set_option(websocket::stream_base::timeout{.handshake_timeout = std::chrono::seconds(15), .idle_timeout = kIdle, .keep_alive_pings = true});
		stream_.set_option(websocket::stream_base::decorator([worker = place_.worker, authorization = worker_gate::bearer(place_.token)](websocket::request_type& request) {
			request.set("authorization", authorization);
			request.set(worker_gate::kWorkerHeader, worker);
		}));
		stream_.read_message_max(worker_gate::kMaxFrame);
		stream_.text(true);
		stream_.async_handshake(place_.host_header, worker_gate::worker_path(place_.worker, true), [self = this->shared_from_this()](beast::error_code error) {
			if (error) return self->started(false);
			self->open_ = true;
			self->started(true);
			self->read_next();
		});
	}
	void started(bool good) {
		if (auto done = std::exchange(done_, nullptr)) done(good);
	}
	void read_next() {
		stream_.async_read(buffer_, [self = this->shared_from_this()](beast::error_code error, std::size_t) {
			if (error) return self->closed();
			auto text = beast::buffers_to_string(self->buffer_.data());
			self->buffer_.consume(self->buffer_.size());
			self->events_.on_message(std::move(text));
			self->read_next();
		});
	}
	void write_next() {
		stream_.async_write(net::buffer(queue_.front()), [self = this->shared_from_this()](beast::error_code error, std::size_t) {
			if (error) return self->closed();
			self->queue_.pop_front();
			if (self->open_ && !self->queue_.empty()) self->write_next();
		});
	}
	void closed() {
		if (!open_.exchange(false)) return;
		beast::get_lowest_layer(stream_).close();
		events_.on_closed();
	}

	net::io_context& io_;
	tcp::resolver resolver_;
	Stream stream_;
	Place place_;
	std::atomic<bool>& open_;
	GateSocket::Events events_;
	std::function<void(bool)> done_;
	beast::flat_buffer buffer_;
	std::deque<std::string> queue_;
};

} // namespace

struct GateSocket::Impl {
	net::io_context io{1};
	ssl::context tls{ssl::context::tls_client};
	std::atomic<bool> open{false};
	std::shared_ptr<Line> line;
	std::thread thread;

	~Impl() {
		io.stop();
		if (thread.joinable()) thread.join();
	}
};

GateSocket::GateSocket(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
GateSocket::~GateSocket() = default;

std::unique_ptr<GateSocket> GateSocket::open(const worker_gate::GateUrl& control, const std::string& worker, const std::string& token, std::chrono::milliseconds within, Events events) {
	const auto url = lapilli::url::parse(control.base);
	if (!url) return nullptr;
	Place place{.tls = url->protocol == "https:", .host = url->bare_hostname(), .port = std::to_string(url->effective_port()), .host_header = control.host, .worker = worker, .token = token};
	auto impl = std::make_unique<Impl>();
	if (place.tls) {
		lapilli::http::configure_client_tls(impl->tls.native_handle());
		impl->line = std::make_shared<BeastLine<beast::ssl_stream<beast::tcp_stream>>>(impl->io, std::move(place), impl->open, std::move(events), impl->io, impl->tls);
	} else {
		impl->line = std::make_shared<BeastLine<beast::tcp_stream>>(impl->io, std::move(place), impl->open, std::move(events), impl->io);
	}
	std::promise<bool> opened;
	auto result = opened.get_future();
	impl->line->start(within, [&opened](bool good) { opened.set_value(good); });
	impl->thread = std::thread([io = &impl->io] { io->run(); });
	//どの段にも期限があるので、必ず答えが来る
	if (!result.get()) return nullptr;
	return std::make_unique<GateSocket>(std::move(impl));
}

bool GateSocket::send(std::string text) {
	if (!impl_->open) return false;
	impl_->line->send(std::move(text));
	return true;
}

bool GateSocket::is_open() const { return impl_->open; }

} // namespace concordia::worker
