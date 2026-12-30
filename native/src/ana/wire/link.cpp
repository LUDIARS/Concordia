// Domain: ana-engine
#include "ana/wire/link.hpp"

#include "ana/wire/tls_setup.hpp"

#include <utility>

namespace concordia::ana::wire {

namespace net = boost::asio;
using boost::system::error_code;

namespace {
//読まない相手に書き溜める上限。超えたら閉じる
constexpr std::size_t kMaxOutgoing = 256;
}

Link::Link(net::ip::tcp::socket socket, net::ssl::context& context, LinkOptions options)
	: stream_(std::move(socket), context), timer_(stream_.get_executor()), options_(options), reader_(options.max_frame_bytes) {}

void Link::handshake(net::ssl::stream_base::handshake_type type, std::function<void(const error_code&)> done) {
	stream_.async_handshake(type, [self = shared_from_this(), done = std::move(done)](const error_code& ec) { done(ec); });
}

std::string Link::peer_key() { return wire::peer_key(stream_.native_handle()); }

void Link::open(Events events) {
	events_ = std::make_shared<Events>(std::move(events));
	watch();
	read();
}

void Link::read() {
	stream_.async_read_some(net::buffer(chunk_), [self = shared_from_this()](const error_code& ec, std::size_t size) {
		if (self->closed_) return;
		if (ec) return self->close("接続が切れた: " + ec.message());
		self->on_read(std::string_view(self->chunk_.data(), size));
		if (!self->closed_) self->read();
	});
}

void Link::on_read(std::string_view bytes) {
	reader_.push(bytes);
	while (!closed_) {
		auto frame = reader_.next();
		if (!frame) return close("フレームの違反: " + std::string(name_of(frame.error())));
		if (!*frame) return;
		on_frame(std::move(**frame));
	}
}

void Link::on_frame(Frame frame) {
	if (frame.kind == FrameKind::pong) {
		if (awaiting_pong_ && frame.request_id == ping_id_) {
			awaiting_pong_ = false;
			watch();
		}
		return;
	}
	if (!awaiting_pong_) watch();
	if (frame.kind == FrameKind::ping) {
		if (auto pong = encode_frame({FrameKind::pong, frame.request_id, {}}, options_.max_frame_bytes)) send(std::move(*pong));
		return;
	}
	//呼び先が close しても、呼んでいる間は残す
	const auto events = events_;
	if (events) events->frame(std::move(frame));
}

void Link::watch() {
	timer_.expires_after(options_.ping_interval);
	timer_.async_wait([self = shared_from_this()](const error_code& ec) {
		if (!ec && !self->closed_ && !self->awaiting_pong_) self->ping();
	});
}

void Link::ping() {
	auto bytes = encode_frame({FrameKind::ping, ++ping_id_, {}}, options_.max_frame_bytes);
	if (!bytes) return close("ping を作れない");
	awaiting_pong_ = true;
	send(std::move(*bytes));
	if (closed_) return;
	timer_.expires_after(options_.pong_timeout);
	timer_.async_wait([self = shared_from_this(), id = ping_id_](const error_code& ec) {
		if (!ec && !self->closed_ && self->awaiting_pong_ && self->ping_id_ == id) self->close("pong が返らない");
	});
}

void Link::send(std::string bytes) {
	if (closed_) return;
	if (outgoing_.size() >= kMaxOutgoing) return close("相手が読まない");
	outgoing_.push_back(std::move(bytes));
	if (outgoing_.size() == 1) write();
}

void Link::write() {
	net::async_write(stream_, net::buffer(outgoing_.front()), [self = shared_from_this()](const error_code& ec, std::size_t) {
		if (self->closed_) return;
		if (ec) return self->close("接続が切れた: " + ec.message());
		self->outgoing_.pop_front();
		if (!self->outgoing_.empty()) self->write();
	});
}

void Link::close(const std::string& reason) {
	if (std::exchange(closed_, true)) return;
	//持ち主が closed の中で最後の参照を放しても、ここを抜けるまでは残す
	const auto self = shared_from_this();
	timer_.cancel();
	error_code ignored;
	stream_.next_layer().close(ignored);
	//持ち主と互いに参照したまま残らないように、先に放す
	if (const auto events = std::exchange(events_, nullptr)) events->closed(reason);
}

} // namespace concordia::ana::wire
