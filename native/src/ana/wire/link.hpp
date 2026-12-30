// Domain: ana-engine
// TLS の 1 本の接続の上のフレームの読み書き (wire の内部。client と server が共に使う)。
//   - ping / pong はここで済ませ、要求・応答・エラーだけを渡す
//   - フレームの違反・切断・pong の無応答では閉じ、closed を一度だけ呼ぶ
// Thread-safety: io_context を回す 1 本の糸だけから触る。コールバックもその糸で呼ぶ。
#pragma once
#include "ana/wire/frame.hpp"

#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/steady_timer.hpp>

#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::ana::wire {

struct LinkOptions {
	std::uint32_t max_frame_bytes = 0;
	//最後に揃ったフレームからこの時間が経てば ping を送る
	std::chrono::milliseconds ping_interval{0};
	std::chrono::milliseconds pong_timeout{0};
};

class Link : public std::enable_shared_from_this<Link> {
public:
	struct Events {
		std::function<void(Frame)> frame;
		std::function<void(const std::string&)> closed;
	};

	Link(boost::asio::ip::tcp::socket socket, boost::asio::ssl::context& context, LinkOptions options);

	void handshake(boost::asio::ssl::stream_base::handshake_type type, std::function<void(const boost::system::error_code&)> done);
	//handshake の後に一度だけ
	void open(Events events);
	//符号化済みのフレーム
	void send(std::string bytes);
	void close(const std::string& reason);
	[[nodiscard]] bool closed() const { return closed_; }
	[[nodiscard]] std::string peer_key();

private:
	void read();
	void on_read(std::string_view bytes);
	void on_frame(Frame frame);
	void write();
	void watch();
	void ping();

	boost::asio::ssl::stream<boost::asio::ip::tcp::socket> stream_;
	boost::asio::steady_timer timer_;
	LinkOptions options_;
	FrameReader reader_;
	std::array<char, 16 * 1024> chunk_{};
	std::deque<std::string> outgoing_;
	std::shared_ptr<Events> events_;
	std::uint32_t ping_id_ = 0;
	bool awaiting_pong_ = false;
	bool closed_ = false;
};

} // namespace concordia::ana::wire
