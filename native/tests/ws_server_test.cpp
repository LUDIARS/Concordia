// WS /ws (Lictor の生存通知) と HTTP が同じポートで受けること、claim の判定
// (未知セッション・enrollment 不一致は 1008)、hello の形、ws_clients の増減と
// last_seen_at、lost からの復帰。契約は Lictor/spec/interface/concordia-client.md と
// TS 版 src/api/ws.ts。
#include "http/ws_server.hpp"
#include "sessions/repository.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <filesystem>
#include <thread>

using namespace concordia;
using lapilli::json::Json;
using lapilli::sqlite::Database;
using namespace std::chrono_literals;

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;

namespace {

const std::string kId = "lictor-11111111-2222-3333-4444-555555555555";

bool wait_until(const std::function<bool()>& ok, std::chrono::milliseconds limit = 3000ms) {
	const auto end = std::chrono::steady_clock::now() + limit;
	while (std::chrono::steady_clock::now() < end) {
		if (ok()) return true;
		std::this_thread::sleep_for(10ms);
	}
	return ok();
}

struct Client {
	net::io_context ioc;
	websocket::stream<beast::tcp_stream> ws{ioc};
	beast::flat_buffer buffer;

	void connect(std::uint16_t port, const std::string& target) {
		tcp::resolver resolver(ioc);
		beast::get_lowest_layer(ws).connect(resolver.resolve("127.0.0.1", std::to_string(port)));
		ws.handshake("127.0.0.1", target);
	}
	//1 フレーム読む。閉じられたら nullopt (理由は ws.reason())
	std::optional<std::string> read() {
		std::optional<std::string> text;
		bool done = false;
		ws.async_read(buffer, [&](beast::error_code ec, std::size_t) {
			done = true;
			if (!ec) {
				text = beast::buffers_to_string(buffer.data());
				buffer.consume(buffer.size());
			}
		});
		ioc.restart();
		ioc.run_for(3000ms);
		LAPILLI_CHECK(done);
		return text;
	}
	void send(const std::string& text) {
		ws.text(true);
		ws.write(net::buffer(text));
	}
	void close() {
		beast::error_code ignored;
		ws.close(websocket::close_code::normal, ignored);
	}
};

struct Fixture {
	std::filesystem::path path = std::filesystem::temp_directory_path() /
		("cc-ws-" + lapilli::crypto::random_hex(6) + ".db");
	std::atomic<std::int64_t> now_sec{1'767'225'600};
	std::unique_ptr<sessions::SessionRepository> repo;
	std::shared_ptr<std::atomic_size_t> connections = std::make_shared<std::atomic_size_t>(0);
	std::unique_ptr<lapilli::http::Server> server;
	std::uint16_t port = 0;

	explicit Fixture(bool authorize = true) {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		options.busy_timeout_ms = 2000;
		auto db = Database::open(path.string(), options);
		sessions::ensure_session_schema(db);
		repo = std::make_unique<sessions::SessionRepository>(std::move(db));

		lapilli::http::ServerOptions server_options;
		server_options.threads = 1;
		http::WsServerDeps deps;
		deps.sessions = repo.get();
		if (authorize) deps.authorize_upgrade = [](const auto&) { return true; };
		deps.now_sec = [this] { return now_sec.load(); };
		server = std::make_unique<lapilli::http::Server>(server_options, http::with_session_ws(
			[](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) {
				responder.send(lapilli::http::ServerResponse::json(200, "{\"path\":\"" + request.path + "\"}"));
			},
			std::move(deps), connections));
		port = server->listen();
		server->start();
	}
	~Fixture() {
		server->stop();
		server->wait();
		server.reset();
		repo.reset();
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
	}

	void register_session(const std::string& metadata = R"({"wrapped_by":"lictor"})") {
		sessions::RegisterSessionInput input;
		input.id = kId;
		input.provider = "claude-code";
		input.repo_path = "/repo/Concordia";
		input.host = "vm";
		input.metadata = metadata;
		repo->register_session(input, now_sec.load());
	}
	void set_status(const std::string& status) {
		lapilli::sqlite::OpenOptions options;
		options.busy_timeout_ms = 2000;
		auto db = Database::open(path.string(), options);
		auto stmt = db.prepare("UPDATE sessions SET status = ?, last_seen_at = 100 WHERE id = ?");
		stmt.bind_all(status, kId);
		stmt.run();
	}
};

} // namespace

LAPILLI_TEST("ws: HTTP and /ws share one port, hello has no registered, ws_clients tracks connect/disconnect") {
	Fixture f;
	f.register_session();

	//同じポートで HTTP も答える
	lapilli::http::ClientRequest request;
	request.url = "http://127.0.0.1:" + std::to_string(f.port) + "/v1/sessions";
	request.timeout = 5000ms;
	const auto http_response = lapilli::http::try_fetch(request);
	LAPILLI_CHECK(http_response && http_response->status == 200);
	LAPILLI_CHECK(http_response && http_response->body.find("/v1/sessions") != std::string::npos);

	Client client;
	client.connect(f.port, "/ws?session=" + kId);
	const auto hello_text = client.read();
	LAPILLI_CHECK(hello_text.has_value());
	const auto hello = lapilli::json::parse(*hello_text);
	LAPILLI_CHECK_EQ(hello.at("type").get<std::string>(), std::string("hello"));
	LAPILLI_CHECK_EQ(hello.at("session_id").get<std::string>(), kId);
	LAPILLI_CHECK(!hello.contains("registered"));
	LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->ws_clients == 1; }));
	LAPILLI_CHECK_EQ(f.connections->load(), std::size_t{1});

	//受信フレームは捨てられ、接続は保持される
	client.send(R"({"type":"anything"})");
	std::this_thread::sleep_for(50ms);
	LAPILLI_CHECK_EQ(f.repo->find(kId)->ws_clients, std::int64_t{1});

	f.now_sec = 1'767'225'900;
	client.close();
	LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->ws_clients == 0; }));
	LAPILLI_CHECK_EQ(f.repo->find(kId)->last_seen_at, std::int64_t{1'767'225'900});
	LAPILLI_CHECK(wait_until([&] { return f.connections->load() == 0; }));
}

LAPILLI_TEST("ws: unknown session and enrollment mismatch close with 1008, observer gets hello") {
	Fixture f;
	f.register_session(R"({"concordia_spawn_id":"spawn-secret"})");

	{
		Client client;
		client.connect(f.port, "/ws?session=lictor-unknown");
		LAPILLI_CHECK(!client.read().has_value());
		LAPILLI_CHECK_EQ(static_cast<int>(client.ws.reason().code), 1008);
		LAPILLI_CHECK_EQ(std::string(client.ws.reason().reason), std::string("unknown session id"));
	}
	{
		//enrollment が無い・違う claim は 1008 (Lictor は再接続を止める)
		Client client;
		client.connect(f.port, "/ws?session=" + kId);
		LAPILLI_CHECK(!client.read().has_value());
		LAPILLI_CHECK_EQ(static_cast<int>(client.ws.reason().code), 1008);
		LAPILLI_CHECK_EQ(f.repo->find(kId)->ws_clients, std::int64_t{0});
	}
	{
		Client client;
		client.ws.set_option(websocket::stream_base::decorator([](websocket::request_type& r) { r.set("x-concordia-enrollment", "spawn-secret"); }));
		client.connect(f.port, "/ws?session=" + kId);
		const auto hello = lapilli::json::parse(*client.read());
		LAPILLI_CHECK_EQ(hello.at("session_id").get<std::string>(), kId);
		LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->ws_clients == 1; }));
		client.close();
		LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->ws_clients == 0; }));
	}
	{
		//session 無しは observer。hello の session_id は null
		Client client;
		client.connect(f.port, "/ws");
		const auto hello = lapilli::json::parse(*client.read());
		LAPILLI_CHECK_EQ(hello.at("type").get<std::string>(), std::string("hello"));
		LAPILLI_CHECK(hello.at("session_id").is_null());
		client.close();
	}
}

LAPILLI_TEST("ws: reconnect revives a lost session") {
	Fixture f;
	f.register_session();
	f.set_status("lost");
	LAPILLI_CHECK_EQ(f.repo->find(kId)->status, std::string("lost"));

	Client client;
	client.connect(f.port, "/ws?session=" + kId);
	LAPILLI_CHECK(client.read().has_value());
	LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->status == "active"; }));
	LAPILLI_CHECK_EQ(f.repo->find(kId)->last_seen_at, f.now_sec.load());
	client.close();
	LAPILLI_CHECK(wait_until([&] { return f.repo->find(kId)->ws_clients == 0; }));
}

LAPILLI_TEST("ws: no authorizer rejects the upgrade before a registered session is attached") {
	Fixture f(false);
	f.register_session();
	Client client;
	tcp::resolver resolver(client.ioc);
	beast::get_lowest_layer(client.ws).connect(resolver.resolve("127.0.0.1", std::to_string(f.port)));
	websocket::response_type response;
	beast::error_code error;
	client.ws.handshake(response, "127.0.0.1", "/ws?session=" + kId, error);
	LAPILLI_CHECK(error);
	LAPILLI_CHECK_EQ(response.result_int(), 403U);
	LAPILLI_CHECK_EQ(f.repo->find(kId)->ws_clients, 0);
}

LAPILLI_TEST("ws: enrollment material is forbidden in the URL") {
	Fixture f;
	f.register_session();
	Client client;
	tcp::resolver resolver(client.ioc);
	beast::get_lowest_layer(client.ws).connect(resolver.resolve("127.0.0.1", std::to_string(f.port)));
	websocket::response_type response;
	beast::error_code error;
	client.ws.handshake(response, "127.0.0.1", "/ws?session=" + kId + "&enrollment=fixture-only", error);
	LAPILLI_CHECK(error);
	LAPILLI_CHECK_EQ(response.result_int(), 400U);
	LAPILLI_CHECK_EQ(f.repo->find(kId)->ws_clients, 0);
}
