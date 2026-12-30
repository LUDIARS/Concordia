// Domain: web-access
// Cernere の project WS: 時間切れ・届かない・切れた時 (web_sso_channel_test の続き)
#include "web_sso_channel_kit.hpp"

using namespace concordia::test::cernere_socket;
using namespace concordia::web_sso;
using lapilli::Json;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

LAPILLI_TEST("答えが無ければ時間切れで CernereUnavailable、ping には pong を返す") {
	std::mutex mutex;
	std::optional<Json> pong;
	FakeCernere cernere([&](Ws& ws, const std::string&) {
		write_json(ws, Json{{"type", "ping"}, {"ts", 42}});
		for (;;) {
			const Json msg = lapilli::json::parse(read_text(ws));
			if (msg["type"] == "pong") {
				std::lock_guard lock(mutex);
				pong = msg;
			}
		}
	});
	FetchLog log;
	auto o = options_for(cernere.url(), log);
	o.timeout = 400ms;
	CernereProjectChannel channel(std::move(o));
	LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", "verify", Json::object()), CernereUnavailable);
	std::lock_guard lock(mutex);
	LAPILLI_CHECK(pong && *pong == Json({{"type", "pong"}, {"ts", 42}}));
	channel.close();
}

LAPILLI_TEST("project login が通らない・届かない・token が無いときは CernereUnavailable") {
	FakeCernere cernere([](Ws&, const std::string&) {});
	FetchLog log;
	CernereProjectChannel refused(options_for(cernere.url(), log, 401, "{}"));
	LAPILLI_CHECK_THROWS_AS(refused.request("enterprise", "verify", Json::object()), CernereUnavailable);
	CernereProjectChannel empty(options_for(cernere.url(), log, 200, R"({"expiresIn":10})"));
	LAPILLI_CHECK_THROWS_AS(empty.request("enterprise", "verify", Json::object()), CernereUnavailable);
	auto o = options_for(cernere.url(), log);
	o.fetch = [](const lapilli::http::ClientRequest&) -> std::optional<lapilli::http::ClientResponse> { return std::nullopt; };
	CernereProjectChannel unreachable(std::move(o));
	LAPILLI_CHECK_THROWS_AS(unreachable.request("enterprise", "verify", Json::object()), CernereUnavailable);
	LAPILLI_CHECK_EQ(cernere.connections.load(), 0);
}

LAPILLI_TEST("Cernere が切ったら待ちは CernereUnavailable、次の要求はつなぎ直す。close の後は CernereUnavailable") {
	FakeCernere cernere([](Ws& ws, const std::string&) {
		(void)read_text(ws);
		ws.close(websocket::close_code::going_away);
	});
	FetchLog log;
	CernereProjectChannel channel(options_for(cernere.url(), log));
	LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", "verify", Json::object()), CernereUnavailable);
	LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", "verify", Json::object()), CernereUnavailable);
	LAPILLI_CHECK_EQ(cernere.connections.load(), 2);
	channel.close();
	LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", "verify", Json::object()), CernereUnavailable);
	LAPILLI_CHECK_EQ(cernere.connections.load(), 2);
}

LAPILLI_TEST("project_socket_url: http は ws、https は wss、base の path は使わない") {
	LAPILLI_CHECK(project_socket_url("https://c.example.com/base", "a b") == std::optional<std::string>("wss://c.example.com/ws/project?token=a+b"));
	LAPILLI_CHECK(project_socket_url("http://127.0.0.1:8080", "t") == std::optional<std::string>("ws://127.0.0.1:8080/ws/project?token=t"));
	LAPILLI_CHECK(!project_socket_url("ftp://x", "t"));
}
