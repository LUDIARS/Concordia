// Domain: web-access
// Cernere の project WS の口 (TS 版 src/web-sso/cernere-project-channel.test.ts と同じ場合)。
// Cernere の側は Beast の WebSocket で手元に立て、project token の HTTP は偽物を渡す。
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

using namespace concordia::web_sso;
using lapilli::Json;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

namespace {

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

std::string read_text(Ws& ws) {
	beast::flat_buffer buffer;
	ws.read(buffer);
	return beast::buffers_to_string(buffer.data());
}
void write_json(Ws& ws, const Json& value) {
	ws.text(true);
	ws.write(net::buffer(lapilli::json::stringify(value)));
}

struct FetchLog {
	std::mutex mutex;
	std::vector<lapilli::http::ClientRequest> requests;
};

ProjectChannelOptions options_for(const std::string& url, FetchLog& log, int status = 200, std::string body = R"({"accessToken":"ptok","expiresIn":3600})") {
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
void answer_loop(Ws& ws, const std::function<std::optional<Json>(const Json&)>& answer) {
	for (;;) {
		const Json msg = lapilli::json::parse(read_text(ws));
		if (auto reply = answer(msg)) write_json(ws, *reply);
	}
}

} // namespace

LAPILLI_TEST("project_credentials で token を取り、request_id で応答を対応付け、token と接続を使い回す") {
	std::mutex seen_mutex;
	std::string seen_target;
	FakeCernere cernere([&](Ws& ws, const std::string& target) {
		{
			std::lock_guard lock(seen_mutex);
			seen_target = target;
		}
		answer_loop(ws, [](const Json& msg) -> std::optional<Json> {
			return Json{{"type", "module_response"}, {"request_id", msg["request_id"]},
				{"payload", {{"echo", msg["action"]}, {"module", msg["module"]}, {"got", msg["payload"]}}}};
		});
	});
	FetchLog log;
	CernereProjectChannel channel(options_for(cernere.url(), log));
	const Json first = channel.request("enterprise", "verify", Json{{"enterpriseToken", "et"}});
	LAPILLI_CHECK(first["echo"] == "verify" && first["module"] == "enterprise" && first["got"]["enterpriseToken"] == "et");
	const Json second = channel.request("enterprise", "login", Json{{"assertion", "jwt"}});
	LAPILLI_CHECK(second["echo"] == "login");
	LAPILLI_CHECK_EQ(log.requests.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cernere.connections.load(), 1);
	const auto& login = log.requests.front();
	LAPILLI_CHECK_EQ(login.method, std::string("POST"));
	LAPILLI_CHECK_EQ(login.url, cernere.url() + "/api/auth/login");
	LAPILLI_CHECK(lapilli::json::parse(login.body) == Json({{"grant_type", "project_credentials"}, {"client_id", "cid"}, {"client_secret", "csecret"}}));
	std::lock_guard lock(seen_mutex);
	LAPILLI_CHECK_EQ(seen_target, std::string("/ws/project?token=ptok"));
	channel.close();
}

LAPILLI_TEST("Cernere の error 応答は CernereRejected (message を持つ)") {
	FakeCernere cernere([](Ws& ws, const std::string&) {
		answer_loop(ws, [](const Json& msg) -> std::optional<Json> {
			return Json{{"type", "error"}, {"request_id", msg["request_id"]}, {"message", "expired"}};
		});
	});
	FetchLog log;
	CernereProjectChannel channel(options_for(cernere.url(), log));
	bool rejected = false;
	try {
		channel.request("enterprise", "verify", Json::object());
	} catch (const CernereRejected& error) {
		rejected = std::string(error.what()) == "expired";
	}
	LAPILLI_CHECK(rejected);
	channel.close();
}

LAPILLI_TEST("Cernere の障害の error は、断られたのと分けて CernereUnavailable") {
	FakeCernere cernere([](Ws& ws, const std::string&) {
		answer_loop(ws, [](const Json& msg) -> std::optional<Json> {
			Json reply{{"type", "error"}, {"request_id", msg["request_id"]}, {"code", "command_error"}, {"message", "x"}};
			const std::string action = msg["action"].get<std::string>();
			if (action == "outage") reply["error"] = Json{{"code", "enterprise_unavailable"}, {"retryable", true}};
			if (action == "refused") reply["error"] = Json{{"code", "unauthenticated"}, {"retryable", false}};
			if (action == "odd") reply["error"] = Json{{"code", "unauthenticated"}, {"retryable", "true"}};
			//error を載せない版。文は決まったものだけを読む
			if (action == "old-outage") reply["message"] = "Enterprise session is temporarily unavailable";
			if (action == "old-refused") reply["message"] = "Enterprise authorization could not be verified";
			//error があれば、文では決めない
			if (action == "refused") reply["message"] = "Enterprise session is temporarily unavailable";
			return reply;
		});
	});
	FetchLog log;
	CernereProjectChannel channel(options_for(cernere.url(), log));
	for (const char* action : {"outage", "old-outage"}) {
		LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", action, Json::object()), CernereUnavailable);
	}
	for (const char* action : {"refused", "odd", "old-refused"}) {
		LAPILLI_CHECK_THROWS_AS(channel.request("enterprise", action, Json::object()), CernereRejected);
	}
	channel.close();
}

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
