// Domain: chat-platforms
// 外へ張る WebSocket の 1 本 (Boost.Beast、TLS か試験用の素の TCP)。Discord の Gateway と Slack の Socket Mode が使う。
//   - io_context の糸 1 本の上だけで使う (send / close もその糸から呼ぶ)
//   - 開けたか・受けた文・閉じたことを LinkEvents で返す。失敗の理由は段と Beast の文言だけ (URL やトークンは含めない)
//   - close は TCP ごと閉じる (1000 / 1001 では閉じない。Discord は session を残し、続きから繋げる)
// Beast のヘッダを引くので、lapilli_boost をつないだ .cpp からだけ include する。
#pragma once
#include <lapilli/http/tls.hpp>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <chrono>
#include <concepts>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

namespace concordia::notify::ws {

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = net::ip::tcp;

struct Target {
	std::string host;
	std::string port;
	std::string host_header;
	std::string path;
	bool tls = true;
};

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

struct LinkOptions {
	std::string user_agent;
	//開いた後の時間切れ。無ければ Beast の client の既定 (suggested)
	std::optional<websocket::stream_base::timeout> timeout;
	std::size_t read_message_max = 16u << 20;
};

template <class NextLayer>
class WsLink final : public Link, public std::enable_shared_from_this<WsLink<NextLayer>> {
public:
	template <class... Args>
		requires std::constructible_from<websocket::stream<NextLayer>, Args...>
	WsLink(net::io_context& ioc, Target target, LinkEvents events, LinkOptions options, Args&&... args)
		: resolver_(ioc), ws_(std::forward<Args>(args)...), target_(std::move(target)), events_(std::move(events)), options_(std::move(options)) {}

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

	void close() override {
		if (closing_) return;
		closing_ = true;
		open_ = false;
		drop_unsent();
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
		ws_.set_option(websocket::stream_base::decorator([agent = options_.user_agent](websocket::request_type& request) {
			request.set(beast::http::field::user_agent, agent);
		}));
		ws_.async_handshake(target_.host_header, target_.path, [self = this->shared_from_this()](beast::error_code ec) {
			if (ec || self->closing_) return self->fail_open("websocket handshake", ec);
			beast::get_lowest_layer(self->ws_).expires_never();
			self->ws_.set_option(self->options_.timeout.value_or(websocket::stream_base::timeout::suggested(beast::role_type::client)));
			self->ws_.read_message_max(self->options_.read_message_max);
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
			if (self->open_ && !self->outbox_.empty()) self->write_next();
		});
	}

	//まだ送り始めていない文を捨てる。先頭は async_write が本文を借りているので、終わりの handler が外すまで残す
	void drop_unsent() {
		while (outbox_.size() > 1) outbox_.pop_back();
	}

	void finish(beast::error_code ec) {
		if (reported_) return;
		reported_ = true;
		open_ = false;
		drop_unsent();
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
	LinkOptions options_;
	beast::flat_buffer buffer_;
	std::deque<std::string> outbox_;	//空でなければ先頭を送っている最中
	bool open_ = false;
	bool closing_ = false;
	bool reported_ = false;
};

//target に合わせて TLS か素の TCP の WsLink を作り、開き始める
inline std::shared_ptr<Link> open_link(net::io_context& ioc, ssl::context& tls, const Target& target, LinkEvents events, LinkOptions options,
	std::chrono::milliseconds connect_timeout) {
	if (target.tls) {
		auto l = std::make_shared<WsLink<beast::ssl_stream<beast::tcp_stream>>>(ioc, target, std::move(events), std::move(options), ioc, tls);
		l->start(connect_timeout);
		return l;
	}
	auto l = std::make_shared<WsLink<beast::tcp_stream>>(ioc, target, std::move(events), std::move(options), ioc);
	l->start(connect_timeout);
	return l;
}

} // namespace concordia::notify::ws
