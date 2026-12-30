// Domain: web-access
// 偽の Cernere の project WS (web_sso_channel・web_sso_channel_outage)
#pragma once
#include "web_sso/project_channel.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

namespace concordia::test::cernere_socket {

using namespace concordia::web_sso;
using lapilli::Json;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

using Ws = websocket::stream<beast::tcp_stream>;

//1 本ずつ受ける偽の Cernere。接続ごとに behave(ws, target) を呼ぶ
struct FakeCernere {
	net::io_context ioc;
	tcp::acceptor acceptor{ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0)};
	std::function<void(Ws&, const std::string&)> behave;
	std::thread thread;
	std::atomic<int> connections{0};
	std::atomic<bool> stopping{false};

	explicit FakeCernere(std::function<void(Ws&, const std::string&)> b) : behave(std::move(b)) {
		thread = std::thread([this] {
			for (;;) {
				tcp::socket socket(ioc);
				beast::error_code ec;
				acceptor.accept(socket, ec);
				if (ec || stopping) return;
				++connections;
				try {
					Ws ws(std::move(socket));
					beast::flat_buffer buffer;
					bhttp::request<bhttp::string_body> req;
					bhttp::read(ws.next_layer(), buffer, req);
					ws.accept(req);
					behave(ws, std::string(req.target()));
				} catch (const std::exception&) {
				}
			}
		});
	}
	~FakeCernere() {
		//止まっている accept は close では起きないので、1 本つないで起こす
		stopping = true;
		beast::error_code ignored;
		net::io_context wake_ioc;
		tcp::socket wake(wake_ioc);
		wake.connect(acceptor.local_endpoint(), ignored);
		if (thread.joinable()) thread.join();
	}
	[[nodiscard]] std::string url() const { return "http://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()); }
};

inline std::string read_text(Ws& ws) {
	beast::flat_buffer buffer;
	ws.read(buffer);
	return beast::buffers_to_string(buffer.data());
}
inline void write_json(Ws& ws, const Json& value) {
	ws.text(true);
	ws.write(net::buffer(lapilli::json::stringify(value)));
}

struct FetchLog {
	std::mutex mutex;
	std::vector<lapilli::http::ClientRequest> requests;
};

inline ProjectChannelOptions options_for(const std::string& url, FetchLog& log, int status = 200, std::string body = R"({"accessToken":"ptok","expiresIn":3600})") {
	ProjectChannelOptions o;
	o.cernere_url = url;
	o.client_id = "cid";
	o.client_secret = "csecret";
	o.timeout = 2000ms;
	o.fetch = [&log, status, body](const lapilli::http::ClientRequest& request) -> std::optional<lapilli::http::ClientResponse> {
		std::lock_guard lock(log.mutex);
		log.requests.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = status;
		response.body = body;
		return response;
	};
	return o;
}

//要求を読み、answer(要求) を返し続ける
inline void answer_loop(Ws& ws, const std::function<std::optional<Json>(const Json&)>& answer) {
	for (;;) {
		const Json msg = lapilli::json::parse(read_text(ws));
		if (auto reply = answer(msg)) write_json(ws, *reply);
	}
}

} // namespace concordia::test::cernere_socket
