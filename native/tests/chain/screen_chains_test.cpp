// Domain: service-chain
// 画面と CLI が、時間のかかる口をチェーンとして始め、続きを受ける所。C++ 版だけにある。
// 本物の HTTP の待ち受けの上で、CLI の送り方 (interfaces::send) と WebSocket からも確かめる。
#include "ana/contract/primitives.hpp"
#include "chain/screen_chains.hpp"
#include "interfaces/remote.hpp"
#include "shared/text.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/test/check.hpp>

#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr const char* kAdmin = "test-admin-token";
constexpr const char* kStart = "/v1/confirm/start";
constexpr const char* kSubmit = "/v1/prs/local/direct";
constexpr std::chrono::seconds kUntilItComes{60};

struct Reply {
	int status = 0;
	Json body;
	[[nodiscard]] std::string code() const { return body.contains("error") && body["error"].is_object() ? body["error"]["code"].get<std::string>() : std::string(); }
};

//今の口の代わり。門が閉じている間は答えない
struct World {
	std::mutex mutex;
	std::condition_variable moved;
	bool open_gate = true;
	int entered = 0;
	std::vector<ServerRequest> seen;
	std::function<ServerResponse(const ServerRequest&)> act = [](const ServerRequest&) { return ServerResponse::json(200, R"({"ok":true,"ratio":0.5})"); };

	std::string db;
	http::Access access{http::AccessOptions{.sso = std::nullopt, .client = nullptr, .admin_token = kAdmin, .now = {}}};
	std::unique_ptr<ScreenChains> chains;
	std::unique_ptr<lapilli::http::Server> server;
	std::string base;

	explicit World(std::string path = ":memory:") : db(std::move(path)) { start(); }
	~World() { stop(); }
	World(const World&) = delete;
	World& operator=(const World&) = delete;

	void start() {
		ScreenChainsOptions options;
		options.access = &access;
		options.answer = [this](const ServerRequest& request) {
			std::unique_lock lock(mutex);
			seen.push_back(request);
			++entered;
			moved.notify_all();
			moved.wait(lock, [this] { return open_gate; });
			return act(request);
		};
		chains = std::make_unique<ScreenChains>(std::move(options), lapilli::sqlite::Database::open(db, {.create = true}));
		lapilli::http::ServerOptions at;
		server = std::make_unique<lapilli::http::Server>(at,
			chains->wrap([](ServerRequest&&, const lapilli::http::Responder& responder) { responder.send(ServerResponse::json(200, R"({"plain":true})")); }));
		base = "http://127.0.0.1:" + std::to_string(server->listen());
		server->start();
	}
	void stop() {
		gate(true);
		if (server) {
			server->stop();
			server->wait();
		}
		if (chains) chains->stop();
		chains.reset();
		server.reset();
	}
	void gate(bool open) {
		const std::lock_guard lock(mutex);
		open_gate = open;
		moved.notify_all();
	}
	void until_entered(int count) {
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(moved.wait_for(lock, kUntilItComes, [&] { return entered >= count; }));
	}

	Reply ask(const std::string& method, const std::string& path, const std::optional<Json>& body = std::nullopt, lapilli::http::Headers headers = {{"x-concordia-admin-token", kAdmin}}) const {
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = base + path;
		request.headers = std::move(headers);
		if (body) request.body = lapilli::json::stringify(*body);
		const auto response = lapilli::http::fetch(request);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json(response.body))};
	}
	Reply read(const std::string& chain, lapilli::http::Headers headers = {}) const { return ask("GET", "/api/chains/" + chain + "/1?afterSeq=0", std::nullopt, std::move(headers)); }
	Reply finished(const std::string& chain) const {
		for (const auto until = std::chrono::steady_clock::now() + kUntilItComes; std::chrono::steady_clock::now() < until;) {
			auto got = read(chain);
			if (got.body.value("chainState", "pending") != "pending") return got;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		LAPILLI_CHECK(false);
		return {};
	}
};

Json asking(const std::string& chain, Json fields = Json::object()) {
	fields["ctx"] = Json{{"chain", chain}, {"call", "1"}, {"unitLimit", 256}};
	return fields;
}

interfaces::Fetch real_fetch() {
	return [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
}

} // namespace

LAPILLI_TEST("時間のかかる口の表: 番号と名前は一つずつで、道の欄だけが変わる") {
	std::map<int, int> numbers;
	for (const auto& each : interfaces::slow_operations()) {
		LAPILLI_CHECK_EQ(++numbers[each.number], 1);
		LAPILLI_CHECK(ana::is_name(each.name) && each.timeout_ms > 0);
		LAPILLI_CHECK(interfaces::find_slow_operation(each.method, each.path) == &each);
	}
	LAPILLI_CHECK_EQ(std::string(interfaces::find_slow_operation("POST", "/v1/prs/local/12/merge")->name), std::string("prs-merge"));
	for (const char* path : {"/v1/prs/local//merge", "/v1/prs/local/12/merge/", "/v1/prs/local/12", "/v1/prs"}) LAPILLI_CHECK(interfaces::find_slow_operation("POST", path) == nullptr);
	LAPILLI_CHECK(interfaces::find_slow_operation("GET", kStart) == nullptr);
}

LAPILLI_TEST("1 秒で終わらなければ pending で返し、読み直して終わりを受ける。同じ番号では二度動かない") {
	World world;
	world.gate(false);
	const auto began = std::chrono::steady_clock::now();
	const auto first = world.ask("POST", kStart, asking("c-1", {{"service", "actio"}}));
	LAPILLI_CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(20));
	LAPILLI_CHECK_EQ(first.status, 200);
	LAPILLI_CHECK_EQ(first.body["chainState"], Json("pending"));
	LAPILLI_CHECK_EQ(first.body["trace"][0]["name"], Json("confirms-start"));
	const auto again = world.ask("POST", kStart, asking("c-1", {{"service", "actio"}}));
	LAPILLI_CHECK_EQ(again.body["chainState"], Json("pending"));
	//同じ番号で中身が違う
	const auto other = world.ask("POST", kStart, asking("c-1", {{"service", "genius"}}));
	LAPILLI_CHECK(other.status == 409 && other.code() == "CHAIN_CONFLICT");
	//取り消せる操作は無い
	const auto cancel = world.ask("POST", "/api/chains/c-1/1/cancel", Json{{"cancelId", "x-1"}, {"reason", "not-needed"}});
	LAPILLI_CHECK_EQ(cancel.status, 409);
	world.gate(true);
	const auto done = world.finished("c-1");
	LAPILLI_CHECK_EQ(done.body["chainState"], Json("succeeded"));
	//整数でない数は、文字列で運ぶ
	LAPILLI_CHECK(done.body["data"]["status"] == Json(200) && done.body["data"]["answer"]["ok"] == Json(true) && done.body["data"]["answer"]["ratio"] == Json("0.5"));
	LAPILLI_CHECK_EQ(world.entered, 1);
	//口には、ctx を外した本文と、もとのヘッダーが届く
	LAPILLI_CHECK_EQ(world.seen[0].body, std::string(R"({"service":"actio"})"));
	LAPILLI_CHECK(world.seen[0].header("x-concordia-admin-token") == std::optional<std::string>(kAdmin));
}

LAPILLI_TEST("ctx の無い要求と、表に無い口は、今までどおり") {
	World world;
	LAPILLI_CHECK(world.ask("POST", kStart, Json{{"service", "actio"}}).body == Json({{"plain", true}}));
	LAPILLI_CHECK(world.ask("POST", "/v1/testing/claim", asking("c-1")).body == Json({{"plain", true}}));
	LAPILLI_CHECK(world.ask("GET", kStart).body == Json({{"plain", true}}));
	LAPILLI_CHECK_EQ(world.entered, 0);
}

LAPILLI_TEST("断られた答え、混雑、中の失敗を分ける") {
	World world;
	world.act = [](const ServerRequest& request) {
		if (request.body.contains("conflict")) return ServerResponse::json(409, R"({"error":"not_ready"})");
		if (request.body.contains("busy")) return ServerResponse::json(503, R"({"error":"busy"})");
		if (request.body.contains("throw")) throw std::runtime_error("private detail");
		return ServerResponse::json(500, R"({"error":"internal"})");
	};
	const auto root = [&](const char* chain, const char* what) {
		world.ask("POST", kStart, asking(chain, {{"what", what}}));
		return world.finished(chain).body;
	};
	const auto refused = root("c-1", "conflict");
	LAPILLI_CHECK(refused["trace"][0]["error"]["kind"] == Json("refused") && refused["trace"][0]["effect"] == Json("none"));
	LAPILLI_CHECK(refused["data"]["status"] == Json(409) && refused["data"]["answer"]["error"] == Json("not_ready"));
	LAPILLI_CHECK(root("c-2", "busy")["trace"][0]["error"]["retryable"] == Json(true));
	for (const char* what : {"throw", "other"}) {
		const auto failed = root(what, what);
		LAPILLI_CHECK(failed["trace"][0]["error"]["kind"] == Json("failed") && failed["trace"][0]["effect"] == Json("unknown"));
		LAPILLI_CHECK(!lapilli::json::stringify(failed).contains("private"));
	}
}

LAPILLI_TEST("管理トークンの要る口は、仕事を始める前に断る。続きは、始めた人にだけ見せる") {
	World world;
	LAPILLI_CHECK_EQ(world.ask("POST", kStart, asking("c-1"), {}).code(), std::string("CHAIN_UNAUTHENTICATED"));
	const auto wrong = world.ask("POST", kStart, asking("c-1"), {{"x-concordia-admin-token", "wrong"}});
	LAPILLI_CHECK(wrong.status == 403 && wrong.code() == "CHAIN_FORBIDDEN");
	LAPILLI_CHECK_EQ(world.entered, 0);
	const lapilli::http::Headers mine{{"x-concordia-client-token", "key-a"}};
	LAPILLI_CHECK_EQ(world.ask("POST", kSubmit, asking("c-2", {{"repo_path", "/x"}}), mine).status, 200);
	LAPILLI_CHECK_EQ(world.read("c-2", mine).status, 200);
	for (const auto& other : {lapilli::http::Headers{}, lapilli::http::Headers{{"x-concordia-client-token", "key-b"}}}) {
		const auto got = world.read("c-2", other);
		LAPILLI_CHECK(got.status == 404 && got.code() == "CHAIN_NOT_FOUND");
	}
	//トンネルを通って来た、だれか分からない人
	LAPILLI_CHECK_EQ(world.read("c-2", {{"cf-connecting-ip", "203.0.113.7"}}).status, 401);
	LAPILLI_CHECK_EQ(world.ask("GET", "/api/chains/c-2").status, 404);
	LAPILLI_CHECK_EQ(world.ask("PUT", "/api/chains/c-2/1").status, 405);
	LAPILLI_CHECK_EQ(world.ask("POST", kStart, asking("not an id")).status, 400);
}

LAPILLI_TEST("再起動の後は、答えの中身を忘れても、同じ番号では動かない") {
	const auto file = (std::filesystem::temp_directory_path() / ("cc-screen-" + shared::random_uuid() + ".db")).string();
	{
		World world(file);
		world.act = [](const ServerRequest&) { return ServerResponse::json(200, R"({"secret":"do-not-keep"})"); };
		world.ask("POST", kStart, asking("c-1", {{"service", "actio"}}));
		LAPILLI_CHECK_EQ(world.finished("c-1").body["chainState"], Json("succeeded"));
		world.stop();
		auto db = lapilli::sqlite::Database::open(file, {});
		{
			auto rows = db.prepare("SELECT record_json FROM screen_chains");
			LAPILLI_CHECK(rows.step());
			LAPILLI_CHECK(!rows.column_text(0).contains("do-not-keep") && !rows.column_text(0).contains("actio"));
		}
		world.start();
		const auto again = world.ask("POST", kStart, asking("c-1", {{"service", "actio"}}));
		LAPILLI_CHECK(again.status == 410 && again.code() == "CHAIN_GONE");
		LAPILLI_CHECK_EQ(world.entered, 1);
	}
	std::filesystem::remove(file);
}

LAPILLI_TEST("WebSocket で続きを受ける。よそのページと公開側からはつながせない") {
	namespace beast = boost::beast;
	World world;
	const auto port = world.base.substr(world.base.rfind(':') + 1);
	world.gate(false);
	world.ask("POST", kStart, asking("c-1"));
	boost::asio::io_context io;
	const auto dial = [&](const std::vector<std::pair<std::string, std::string>>& headers) {
		boost::asio::ip::tcp::socket socket(io);
		socket.connect({boost::asio::ip::make_address("127.0.0.1"), static_cast<std::uint16_t>(std::stoi(port))});
		auto line = std::make_unique<beast::websocket::stream<boost::asio::ip::tcp::socket>>(std::move(socket));
		line->set_option(beast::websocket::stream_base::decorator([&headers](beast::websocket::request_type& request) {
			for (const auto& [name, value] : headers) request.set(name, value);
		}));
		beast::error_code failed;
		line->handshake("127.0.0.1:" + port, "/ws/chains", failed);
		if (failed) line.reset();
		return line;
	};
	LAPILLI_CHECK(!dial({{"Origin", "https://evil.example"}}));
	LAPILLI_CHECK(!dial({{"cf-connecting-ip", "203.0.113.7"}}));
	const auto line = dial({{"Origin", "http://127.0.0.1:" + port}});
	LAPILLI_CHECK(line != nullptr);
	const auto next = [&] {
		beast::flat_buffer buffer;
		line->read(buffer);
		return lapilli::json::parse(beast::buffers_to_string(buffer.data()));
	};
	line->write(boost::asio::buffer(std::string(R"({"type":"chain.read","requestId":1,"chain":"c-1","call":"1","afterSeq":0})")));
	const auto now = next();
	LAPILLI_CHECK(now["type"] == Json("chain.response") && now["envelope"]["chainState"] == Json("pending"));
	world.gate(true);
	const auto pushed = next();
	LAPILLI_CHECK(pushed["type"] == Json("chain.push") && pushed["envelope"]["chainState"] == Json("succeeded"));
	LAPILLI_CHECK_EQ(pushed["envelope"]["data"]["status"], Json(200));
	//知らないメッセージでは切る
	line->write(boost::asio::buffer(std::string(R"({"type":"hello"})")));
	beast::flat_buffer rest;
	beast::error_code closed;
	line->read(rest, closed);
	LAPILLI_CHECK(closed == beast::websocket::error::closed);
}

LAPILLI_TEST("CLI は、受ける Cc には 30 秒を超える操作もチェーンで頼み、一度に答えたときと同じ形で返す") {
	World world;
	world.gate(false);
	int slept = 0;
	interfaces::RemoteConfig config{.base_url = world.base, .client_token = "", .sleep = [&](std::int64_t) {
		if (++slept == 2) world.gate(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}};
	const interfaces::Call call{"POST", kStart, Json{{"service", "actio"}}};
	const auto done = interfaces::send(config, real_fetch(), call, kAdmin);
	LAPILLI_CHECK(done.ok && done.status == 200 && !done.unknown && done.body.value("ok", false));
	LAPILLI_CHECK(slept >= 2 && world.entered == 1);
	world.act = [](const ServerRequest&) { return ServerResponse::json(409, R"({"error":"not_ready"})"); };
	const auto refused = interfaces::send(config, real_fetch(), call, kAdmin);
	LAPILLI_CHECK(!refused.ok && refused.status == 409 && !refused.unknown && refused.body == Json({{"error", "not_ready"}}));
	world.act = [](const ServerRequest&) { return ServerResponse::json(500, "{}"); };
	LAPILLI_CHECK(interfaces::send(config, real_fetch(), call, kAdmin).unknown);
	const auto denied = interfaces::send(config, real_fetch(), call, "wrong");
	LAPILLI_CHECK(denied.status == 403 && !denied.unknown);
	//始める要求の答えを失っても、同じ番号で送り直し、仕事は一度だけ
	world.act = [](const ServerRequest&) { return ServerResponse::json(200, R"({"ok":true})"); };
	const int before = world.entered;
	bool lost = false;
	const interfaces::Fetch flaky = [&](const lapilli::http::ClientRequest& request) {
		auto response = lapilli::http::fetch(request);
		if (request.method == "POST" && !std::exchange(lost, true)) throw std::runtime_error("the answer is lost");
		return response;
	};
	LAPILLI_CHECK(interfaces::send(config, flaky, call, kAdmin).ok);
	LAPILLI_CHECK_EQ(world.entered, before + 1);
}

LAPILLI_TEST("CLI は、チェーンを受けない Cc には今までどおり頼む") {
	std::vector<lapilli::http::ClientRequest> asked;
	const interfaces::Fetch old = [&](const lapilli::http::ClientRequest& request) {
		asked.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = request.method == "GET" ? 404 : 200;
		response.body = request.method == "GET" ? R"({"error":"not_found"})" : R"({"ok":true})";
		return response;
	};
	const interfaces::RemoteConfig config{.base_url = "http://cc.test", .client_token = "k"};
	LAPILLI_CHECK(interfaces::send(config, old, {"POST", kSubmit, Json{{"repo_path", "/x"}}}).ok);
	LAPILLI_CHECK_EQ(asked.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(asked.back().body, std::string(R"({"repo_path":"/x"})"));
}
