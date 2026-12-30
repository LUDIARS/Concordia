// Domain: nexus-intake
// 会話の通し: 本物の連合の口に WebSocket でつなぎ、画面の口から Nexus の役まで往復する (計画の決定 83)。
#include "app/session_chat_runtime.hpp"
#include "session_chat_support.hpp"

#include <lapilli/test/check.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::test;
using namespace std::chrono_literals;

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;

namespace {

constexpr std::int64_t kNow = 1'798'765'432'000;

bool wait_until(const std::function<bool()>& ok, std::chrono::milliseconds limit = 5000ms) {
	const auto end = std::chrono::steady_clock::now() + limit;
	while (std::chrono::steady_clock::now() < end) {
		if (ok()) return true;
		std::this_thread::sleep_for(5ms);
	}
	return ok();
}

//Nexus の役
struct Site {
	net::io_context ioc;
	websocket::stream<beast::tcp_stream> ws{ioc};
	beast::flat_buffer buffer;

	Site(std::uint16_t port, const std::string& id, const std::string& token) {
		beast::get_lowest_layer(ws).connect(net::ip::tcp::endpoint(net::ip::make_address("127.0.0.1"), port));
		ws.handshake("127.0.0.1", "/federation/ws");
		send(Json{{"v", 1}, {"type", "hello"}, {"site_id", id}, {"token", token}});
	}
	void send(const Json& frame) {
		ws.text(true);
		ws.write(net::buffer(frame.dump()));
	}
	//次のフレーム。来なければ type が "timeout"、切れたら "closed"
	Json read(std::chrono::milliseconds timeout = 5000ms) {
		Json out{{"type", "timeout"}};
		bool done = false;
		ws.async_read(buffer, [&](beast::error_code ec, std::size_t) {
			done = true;
			out = ec ? Json{{"type", "closed"}} : Json::parse(beast::buffers_to_string(buffer.data()));
			buffer.consume(buffer.size());
		});
		ioc.restart();
		ioc.run_for(timeout);
		if (!done) {
			beast::get_lowest_layer(ws).cancel();
			ioc.restart();
			ioc.run();
			out = Json{{"type", "timeout"}};
		}
		return out;
	}
};

struct Link {
	TempDb files;
	std::map<std::string, std::string> tokens;
	std::mutex log_mutex;
	std::vector<std::string> logs;
	nexus::ObservationStore observations;
	http::RouteDeps deps;
	std::unique_ptr<federation::FederationRuntime> federation;
	std::unique_ptr<app::SessionChatRuntime> chat;
	std::uint16_t port = 0;

	explicit Link(bool enabled) {
		const auto log = [this](const std::string& line) {
			std::lock_guard lock(log_mutex);
			logs.push_back(line);
		};
		auto sites = std::make_unique<federation::SitesRepo>(files.open(), box(), [] { return kNow / 1000; });
		tokens["site-a"] = *sites->create("site-a", std::string("PC"));
		federation::FederationEnv listen;	//port 0 は空いているポート
		federation = std::make_unique<federation::FederationRuntime>(listen, std::move(sites), log, "test");
		observations.apply("site-a", observed({{"run-1", "active"}}), kNow);
		deps.nexus.observations = &observations;
		deps.nexus.owners = {{"site-a", "user-a"}};
		deps.nexus.now_ms = [] { return kNow; };
		deps.federation_sites.disconnect_site = [this](const std::string& id) { federation->disconnect_site(id); };
		config::MapEnv env;
		if (enabled) env.set("CONCORDIA_SESSION_CHAT", "1");
		chat = std::make_unique<app::SessionChatRuntime>(env, log);
		chat->connect(deps, federation.get(), true);
		port = federation->start();
		chat->start();
	}
	~Link() {
		chat->stop();
		federation->stop();
	}
	Answer get(const std::string& target) { return answer_of(http::handle_session_chat(deps.session_chat, InboundSites::request("GET", target), InboundSites::user("user-a"))); }
	Answer post(const std::string& tail, const Json& body) {
		return answer_of(http::handle_session_chat(deps.session_chat, web_post("/v1/chat/sessions/site-a/run-1/" + tail, body), InboundSites::user("user-a")));
	}
	Answer read(const std::string& after = {}) { return get("/v1/chat/sessions/site-a/run-1" + (after.empty() ? "" : "?after=" + after)); }
	bool online() { return deps.session_chat.relay->connected("site-a"); }
	std::string log_text() {
		std::lock_guard lock(log_mutex);
		std::string out;
		for (const auto& line : logs) out += line + "\n";
		return out;
	}
};

} // namespace

LAPILLI_TEST("通し: 見る → 流れる → 送る → 結果 → 切れる → つながり直して続く → 失効") {
	Link t(true);
	LAPILLI_CHECK_EQ(t.read().error(), std::string("site_offline"));
	std::string cursor;
	{
		Site site(t.port, "site-a", t.tokens["site-a"]);
		LAPILLI_CHECK(site.read().at("type") == Json("welcome"));
		LAPILLI_CHECK(wait_until([&] { return t.online(); }));
		LAPILLI_CHECK(t.read().body.at("status") == Json("connecting"));
		const auto watch = site.read();
		LAPILLI_CHECK(watch.at("type") == Json("chat-watch") && watch.at("run_id") == Json("run-1") && watch.at("user_id") == Json("user-a"));
		//1 つの文が約束の長さいっぱい (日本語 16,000 字 = 48KB) でも、64KB のフレームに収まる
		std::string kana;
		for (int i = 0; i < 16'000; ++i) kana += "あ";
		site.send(snapshot_frame("run-1", {chat_message("m1", 0, 1, "ひみつの話")}, true));
		site.send(snapshot_frame("run-1", {chat_message("m2", 0, 2, kana)}));
		LAPILLI_CHECK(wait_until([&] { return t.read().body.at("messages").size() == 2; }));
		const auto live = t.read();
		LAPILLI_CHECK(live.body.at("status") == Json("live") && live.body.at("messages")[1].at("text") == Json(kana));
		cursor = live.body.at("cursor").get<std::string>();
		LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-1"}, {"text", "ひみつの返事"}}).status, 202);
		const auto sent = site.read();
		LAPILLI_CHECK(sent.at("type") == Json("chat-send") && sent.at("text") == Json("ひみつの返事") && sent.at("sent_at") == Json(kNow));
		site.send(ack_frame("cs-1", "accepted"));
		LAPILLI_CHECK(wait_until([&] { return t.get("/v1/chat/requests/cs-1").body.at("result") == Json("accepted"); }));
		//壊れた会話のフレームでも接続は切れず、記録に本文は出ない
		site.send(Json{{"type", "chat-messages"}, {"run_id", "run-1"}, {"messages", "ひみつの話"}});
		LAPILLI_CHECK_EQ(t.post("control", {{"request_id", "cc-1"}, {"action", "interrupt"}}).status, 202);
		LAPILLI_CHECK(site.read().at("type") == Json("chat-control"));
		site.ws.close(websocket::close_code::normal);
	}
	LAPILLI_CHECK(wait_until([&] { return !t.online(); }));
	LAPILLI_CHECK(t.get("/v1/chat/requests/cc-1").body.at("result") == Json("unknown"));
	LAPILLI_CHECK_EQ(t.read(cursor).status, 503);

	Site site(t.port, "site-a", t.tokens["site-a"]);
	LAPILLI_CHECK(site.read().at("type") == Json("welcome"));	//welcome が先、その後に見直し
	LAPILLI_CHECK(site.read().at("type") == Json("chat-watch"));
	site.send(snapshot_frame("run-1", {chat_message("m1", 0, 1, "ひみつの話"), chat_message("m3", 0, 3, "三")}));
	LAPILLI_CHECK(wait_until([&] { return t.read(cursor).body.at("messages").size() == 1; }));
	LAPILLI_CHECK(t.read(cursor).body.at("messages")[0].at("text") == Json("三"));
	//失効した拠点からは受けない
	{
		auto raw = t.files.open();
		raw.exec("UPDATE federation_sites SET status = 'revoked' WHERE site_id = 'site-a'");
	}
	site.send(messages_frame("run-1", {chat_message("m4", 0, 4, "四")}));
	std::this_thread::sleep_for(200ms);
	LAPILLI_CHECK_EQ(t.read(cursor).body.at("messages").size(), std::size_t{1});
	t.deps.federation_sites.disconnect_site("site-a");
	LAPILLI_CHECK(!t.online() && !t.deps.session_chat.relay->watching("site-a", "run-1"));
	LAPILLI_CHECK(site.read().at("type") == Json("error"));
	LAPILLI_CHECK(t.log_text().find("ひみつ") == std::string::npos);
	LAPILLI_CHECK(t.log_text().find("federation frame rejected: invalid_frame messages: array size out of range") != std::string::npos);
}

LAPILLI_TEST("通し: 旗が切なら、届いた会話のフレームは記録もせずに捨て、接続とタスクの配分はそのまま") {
	Link t(false);
	LAPILLI_CHECK_EQ(t.get("/v1/chat/sessions").error(), std::string("session_chat_disabled"));
	Site site(t.port, "site-a", t.tokens["site-a"]);
	LAPILLI_CHECK(site.read().at("type") == Json("welcome"));
	site.send(snapshot_frame("run-1", {chat_message("m1", 0, 1, "ひみつの話")}));
	site.send(Json{{"type", "chat-messages"}, {"run_id", "run-1"}, {"messages", "ひみつの話"}});
	site.send(Json{{"type", "chat-later"}, {"text", "ひみつの話"}});
	site.send(Json{{"v", 1}, {"type", "task-claim"}, {"request_id", "c-1"}, {"capacity", 1},
		{"capabilities", {{"runner_kind", "personal"}, {"providers", {"claude"}}, {"projects", {"demo"}}, {"contracts", {"subscription"}}, {"data_class_max", "internal"}}}});
	LAPILLI_CHECK(site.read().at("type") == Json("task-assign"));
	const auto logs = t.log_text();
	LAPILLI_CHECK(logs.find("chat") == std::string::npos && logs.find("rejected") == std::string::npos && logs.find("ひみつ") == std::string::npos);
}
