// Domain: web-access
// Cernere の project WS の口 (TS 版 src/web-sso/cernere-project-channel.test.ts と同じ場合)。
// Cernere の側は Beast の WebSocket で手元に立て、project token の HTTP は偽物を渡す。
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
