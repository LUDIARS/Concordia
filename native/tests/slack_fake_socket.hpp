// Domain: chat-platforms
// Slack: 偽の Socket Mode のサーバー (slack_socket・slack_reconnect)
#pragma once
#include "notify/ws_link.hpp"
#include "slack_kit.hpp"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

namespace concordia::test::slack_kit {

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;

using Ws = websocket::stream<beast::tcp_stream>;

//1 本ずつ受ける偽の Socket Mode。接続ごとに behave(ws, 何本目か) を呼ぶ
struct FakeSocketMode {
	net::io_context ioc;
	tcp::acceptor acceptor{ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0)};
	std::function<void(Ws&, int)> behave;
	std::thread thread;
	std::atomic<int> connections{0};
	std::atomic<bool> stopping{false};

	explicit FakeSocketMode(std::function<void(Ws&, int)> b) : behave(std::move(b)) {
		thread = std::thread([this] {
			for (;;) {
				tcp::socket socket(ioc);
				beast::error_code ec;
				acceptor.accept(socket, ec);
				if (ec || stopping) return;
				const int index = ++connections;
				try {
					Ws ws(std::move(socket));
					ws.accept();
					behave(ws, index);
				} catch (const std::exception&) {
				}
			}
		});
	}
	~FakeSocketMode() {
		stopping = true;
		beast::error_code ignored;
		net::io_context wake_ioc;
		tcp::socket wake(wake_ioc);
		wake.connect(acceptor.local_endpoint(), ignored);
		if (thread.joinable()) thread.join();
	}
	[[nodiscard]] std::string url() const { return "ws://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/link/?ticket=t-secret"; }
};

inline std::string read_text(Ws& ws) {
	beast::flat_buffer buffer;
	ws.read(buffer);
	return beast::buffers_to_string(buffer.data());
}

inline void write_text(Ws& ws, const std::string& text) {
	ws.text(true);
	ws.write(net::buffer(text));
}

inline std::string slash_frame(const std::string& id, const std::string& text) {
	Json payload{{"command", "/concordia"}, {"text", text}, {"team_id", kTeam}, {"channel_id", kHub}, {"user_id", "U0USER0001"},
		{"response_url", "https://hooks.slack.com/commands/secret"}};
	return lapilli::json::stringify(Json{{"envelope_id", id}, {"type", "slash_commands"}, {"accepts_response_payload", true}, {"payload", payload}});
}

} // namespace concordia::test::slack_kit
