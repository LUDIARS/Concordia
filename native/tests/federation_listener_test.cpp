// Domain: federation
// 連合の口: 接続元の決まり (TS 版 transport-policy.test.ts)、拠点の登録簿、WebSocket の口と台帳のつなぎ
#include "federation/listener.hpp"
#include "federation/sites_repo.hpp"
#include "federation/task_ledger.hpp"
#include "federation/transport_policy.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <filesystem>
#include <mutex>
#include <thread>

using namespace concordia::federation;
using lapilli::sqlite::Database;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

namespace {

lapilli::sqlite::OpenOptions create_options() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	options.busy_timeout_ms = 2000;
	return options;
}

std::filesystem::path temp_db() {
	return std::filesystem::temp_directory_path() / ("cc-fed-" + lapilli::crypto::random_hex(6) + ".db");
}

struct Client {
	net::io_context ioc;
	websocket::stream<beast::tcp_stream> ws{ioc};
	beast::flat_buffer buffer;

	struct Read {
		std::optional<std::string> text;
		beast::error_code ec;
		bool timed_out = false;
	};

	void connect(std::uint16_t port, const std::string& target = "/federation/ws") {
		tcp::resolver resolver(ioc);
		beast::get_lowest_layer(ws).connect(resolver.resolve("127.0.0.1", std::to_string(port)));
		ws.handshake("127.0.0.1", target);
	}
	void send(const std::string& text) {
		ws.text(true);
		ws.write(net::buffer(text));
	}
	Read read(std::chrono::milliseconds timeout = 3000ms) {
		Read out;
		bool done = false;
		ws.async_read(buffer, [&](beast::error_code ec, std::size_t) {
			done = true;
			out.ec = ec;
			if (!ec) {
				out.text = beast::buffers_to_string(buffer.data());
				buffer.consume(buffer.size());
			}
		});
		ioc.restart();
		ioc.run_for(timeout);
		if (!done) {
			out.timed_out = true;
			beast::get_lowest_layer(ws).cancel();
			ioc.restart();
			ioc.run();
		}
		return out;
	}
	//閉じられるまで読み、閉じた理由の番号を返す (読めたフレームは捨てる)
	int read_until_closed() {
		for (int i = 0; i < 10; ++i) {
			const auto r = read();
			if (r.timed_out) return -1;
			if (r.ec) return static_cast<int>(ws.reason().code);
		}
		return -2;
	}
};

std::string hello(const std::string& site, const std::string& token) {
	return lapilli::json::stringify(lapilli::Json{{"v", 1}, {"type", "hello"}, {"site_id", site}, {"token", token}, {"site_version", "9.9"}});
}

std::string claim(const std::string& request_id) {
	return lapilli::json::stringify(lapilli::Json{{"v", 1}, {"type", "task-claim"}, {"request_id", request_id}, {"capacity", 1},
		{"capabilities", {{"runner_kind", "personal"}, {"providers", {"claude"}}, {"projects", {"demo"}}, {"contracts", {"subscription"}},
			{"data_class_max", "internal"}}}});
}

bool wait_until(const std::function<bool()>& ok, std::chrono::milliseconds limit = 3000ms) {
	const auto end = std::chrono::steady_clock::now() + limit;
	while (std::chrono::steady_clock::now() < end) {
		if (ok()) return true;
		std::this_thread::sleep_for(10ms);
	}
	return ok();
}

struct Setup {
	std::filesystem::path path = temp_db();
	SitesRepo sites{Database::open(path.string(), create_options()), concordia::shared::SecretBox(std::string(32, '\x09')), [] { return std::int64_t{1700000000}; }};
	std::string token_a = *sites.create("site-a", std::string("A"));
	std::string token_b = *sites.create("site-b", std::nullopt);
	std::mutex log_mutex;
	std::vector<std::string> logs;
	std::unique_ptr<FederationListener> listener;
	int counter = 0;
	TaskLedger ledger{TaskLedgerDeps{
		[this](const std::string& id, const Frame& frame) { return listener && listener->send(id, frame); },
		{},
		[] { return std::int64_t{1'000'000}; },
		[this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++counter); },
		kTaskLeaseMs,
	}};
	std::uint16_t port = 0;

	explicit Setup(std::chrono::milliseconds hello_timeout = 10000ms) {
		ListenerOptions options;
		options.port = 0;
		options.hq_version = "test";
		options.hello_timeout = hello_timeout;
		ListenerDeps deps;
		deps.verify_token = [this](const std::string& site, std::string_view token) { return sites.verify_token(site, token); };
		deps.on_connected = [this](const HelloFrame& h) { sites.touch_connected(h.site_id, h.site_version, h.platform); };
		deps.on_seen = [this](const std::string& site) { sites.touch_seen(site); };
		deps.on_task_frame = [this](const std::string& site, const Frame& frame) {
			if (sites.is_active(site)) ledger.handle_frame(site, frame);
		};
		deps.on_detached = [this](const std::string& site) { ledger.detach(site); };
		deps.log = [this](const std::string& message) {
			std::lock_guard lock(log_mutex);
			logs.push_back(message);
		};
		listener = std::make_unique<FederationListener>(std::move(options), std::move(deps));
		port = listener->start();
	}
	~Setup() {
		listener->stop();
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
		std::filesystem::remove(path.string() + "-wal", ignored);
		std::filesystem::remove(path.string() + "-shm", ignored);
	}
	int log_count(const std::string& needle) {
		std::lock_guard lock(log_mutex);
		int n = 0;
		for (const auto& line : logs) n += line.find(needle) != std::string::npos ? 1 : 0;
		return n;
	}
	bool runner_connected(const std::string& id) {
		for (const auto& r : ledger.runners()) {
			if (r.runner_id == id) return r.connected;
		}
		return false;
	}
};

std::string error_frame(std::string_view code, std::string_view message) {
	return lapilli::json::stringify(lapilli::Json{{"v", 1}, {"type", "error"}, {"code", code}, {"message", message}});
}

} // namespace

LAPILLI_TEST("接続元: 角括弧と IPv4 射影の IPv6 を剥がす") {
	LAPILLI_CHECK_EQ(normalize_address("[::1]"), std::string("::1"));
	LAPILLI_CHECK_EQ(normalize_address("::ffff:100.100.1.1"), std::string("100.100.1.1"));
}

LAPILLI_TEST("接続元: tailnet は IP の字面だけで見る") {
	LAPILLI_CHECK(is_tailnet_address("100.64.0.0"));
	LAPILLI_CHECK(is_tailnet_address("100.127.255.255"));
	LAPILLI_CHECK(!is_tailnet_address("100.63.255.255"));
	LAPILLI_CHECK(!is_tailnet_address("100.128.0.0"));
	LAPILLI_CHECK(is_tailnet_address("::ffff:100.100.1.1"));
	LAPILLI_CHECK(is_tailnet_address("fd7a:115c:a1e0::1"));
	LAPILLI_CHECK(!is_tailnet_address("fd7a:115c:a1e1::1"));
	LAPILLI_CHECK(!is_tailnet_address("100.300.1.1"));
	LAPILLI_CHECK(!is_tailnet_address("host.tail1234.ts.net"));
}

LAPILLI_TEST("接続元: loopback") {
	LAPILLI_CHECK(is_loopback_address("127.0.0.1"));
	LAPILLI_CHECK(is_loopback_address("127.1.2.3"));
	LAPILLI_CHECK(is_loopback_address("::1"));
	LAPILLI_CHECK(is_loopback_address("::ffff:127.0.0.1"));
	LAPILLI_CHECK(is_loopback_address("LOCALHOST"));
	LAPILLI_CHECK(!is_loopback_address("10.0.0.1"));
}

LAPILLI_TEST("接続元: 連合の口は loopback か tailnet だけ受ける (CC-FED-T2)") {
	LAPILLI_CHECK(is_allowed_federation_remote("::ffff:100.119.250.60"));
	LAPILLI_CHECK(is_allowed_federation_remote("127.0.0.1"));
	LAPILLI_CHECK(!is_allowed_federation_remote("::ffff:192.168.0.20"));
	LAPILLI_CHECK(!is_allowed_federation_remote(""));
}

LAPILLI_TEST("登録簿: トークンは復号して定数時間で比べる。失効・未登録・空は通さない") {
	const auto path = temp_db();
	{
		SitesRepo sites{Database::open(path.string(), create_options()), concordia::shared::SecretBox(std::string(32, '\x09')), [] { return std::int64_t{42}; }};
		const auto token = *sites.create("site-a", std::nullopt);
		LAPILLI_CHECK(sites.verify_token("site-a", token));
		LAPILLI_CHECK(!sites.verify_token("site-a", token + "x"));
		LAPILLI_CHECK(!sites.verify_token("site-a", ""));
		LAPILLI_CHECK(!sites.verify_token("site-z", token));
		sites.touch_connected("site-a", std::string("1.2"), std::string("win32"));
		Database raw = Database::open(path.string(), create_options());
		auto row = raw.prepare("SELECT last_connected_at, last_seen_at, site_version, platform FROM federation_sites WHERE site_id = 'site-a'");
		const auto got = row.first([](const lapilli::sqlite::Statement& s) {
			return std::to_string(s.column_int64(0)) + "/" + std::to_string(s.column_int64(1)) + "/" + s.column_text(2) + "/" + s.column_text(3);
		});
		LAPILLI_CHECK_EQ(got.value_or("?"), std::string("42/42/1.2/win32"));
		raw.exec("UPDATE federation_sites SET status = 'revoked' WHERE site_id = 'site-a'");
		LAPILLI_CHECK(!sites.verify_token("site-a", token));
		LAPILLI_CHECK(!sites.is_active("site-a"));
		//別の鍵では復号できないので通さない
		SitesRepo other{Database::open(path.string(), create_options()), concordia::shared::SecretBox(std::string(32, '\x08')), [] { return std::int64_t{42}; }};
		const auto token_b = *sites.create("site-b", std::nullopt);
		LAPILLI_CHECK(sites.verify_token("site-b", token_b));
		LAPILLI_CHECK(!other.verify_token("site-b", token_b));
	}
	std::filesystem::remove(path);
}

LAPILLI_TEST("登録簿: 既にある表に要る列が無ければ起動しない") {
	const auto path = temp_db();
	{
		Database raw = Database::open(path.string(), create_options());
		raw.exec("CREATE TABLE federation_sites (site_id TEXT PRIMARY KEY, token_enc TEXT NOT NULL)");
		bool threw = false;
		try {
			SitesRepo sites{Database::open(path.string(), create_options()), concordia::shared::SecretBox(std::string(32, '\x09')), [] { return std::int64_t{0}; }};
		} catch (const SitesSchemaError&) {
			threw = true;
		}
		LAPILLI_CHECK(threw);
	}
	std::filesystem::remove(path);
}

LAPILLI_TEST("口: hello が通れば welcome。claim には台帳が応え、後から入ったタスクもすぐ届く") {
	Setup t;
	Client c;
	c.connect(t.port);
	c.send(hello("site-a", t.token_a));
	LAPILLI_CHECK_EQ(c.read().text.value_or("?"), std::string(R"({"v":1,"type":"welcome","hq_version":"test","pending_events":0})"));
	LAPILLI_CHECK(wait_until([&] { return t.listener->connected_count() == 1; }));
	c.send(claim("c-1"));
	LAPILLI_CHECK_EQ(c.read().text.value_or("?"), std::string(R"({"v":1,"type":"task-assign","request_id":"c-1","assignments":[]})"));
	t.ledger.submit({"demo", "claude", TaskDataClass::Internal, false, "直して", TaskStage::Review});
	const auto assigned = lapilli::json::try_parse(c.read().text.value_or("{}"));
	LAPILLI_CHECK(assigned && (*assigned)["type"] == "task-assign" && (*assigned)["assignments"].size() == 1);
	LAPILLI_CHECK((*assigned)["assignments"][0]["brief"] == "直して");
}

LAPILLI_TEST("口: 管制の側の失敗は、その接続だけを切る。ほかの拠点も、直った後のつなぎ直しも通る") {
	Setup t;
	Client a;
	a.connect(t.port);
	a.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(a.read().text.has_value());
	const auto alter = [&](const char* sql) {
		auto db = Database::open(t.path.string(), create_options());
		db.exec(sql);
	};
	alter("ALTER TABLE federation_sites RENAME TO federation_sites_away");
	{
		Client b;
		b.connect(t.port);
		b.send(hello("site-a", t.token_a));
		LAPILLI_CHECK_EQ(b.read_until_closed(), 1011);
	}
	LAPILLI_CHECK_EQ(t.log_count("federation connection failed"), 1);
	LAPILLI_CHECK_EQ(t.log_count("auth failed"), 0);	//トークンの誤りとしては数えない
	alter("ALTER TABLE federation_sites_away RENAME TO federation_sites");
	a.send(claim("c-1"));
	LAPILLI_CHECK_EQ(a.read().text.value_or("?"), std::string(R"({"v":1,"type":"task-assign","request_id":"c-1","assignments":[]})"));
	Client again;
	again.connect(t.port);
	again.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(again.read().text.value_or("").find("welcome") != std::string::npos);
}

LAPILLI_TEST("口: トークン違い・hello 以外が先・壊れたフレームは error を返して 1008 で切る") {
	Setup t;
	{
		Client c;
		c.connect(t.port);
		c.send(hello("site-a", "wrong"));
		LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("auth_failed", "invalid site credentials"));
		LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	}
	{
		Client c;
		c.connect(t.port);
		c.send(claim("c-1"));
		LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("auth_failed", "hello required first"));
		LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	}
	{
		Client c;
		c.connect(t.port);
		c.send("{not json");
		LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("invalid_frame", "invalid_frame"));
		LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	}
	{
		Client c;
		c.connect(t.port);
		c.send(std::string(9000, ' '));
		LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("invalid_frame", "frame too large before hello"));
		LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	}
	LAPILLI_CHECK_EQ(t.listener->connected_count(), std::size_t{0});
	LAPILLI_CHECK_EQ(t.log_count("federation auth failed"), 1);
}

LAPILLI_TEST("口: 認証の失敗が窓の中で 5 回に達した接続元は hello を見ずに切る") {
	Setup t;
	for (int i = 0; i < 5; ++i) {
		Client c;
		c.connect(t.port);
		c.send(hello("site-a", "wrong"));
		LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	}
	Client c;
	c.connect(t.port);
	LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
	LAPILLI_CHECK_EQ(std::string(c.ws.reason().reason.c_str()), std::string("rate limited"));
}

LAPILLI_TEST("口: hello を待つ期限を過ぎたら切る") {
	Setup t(200ms);
	Client c;
	c.connect(t.port);
	LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("auth_failed", "hello timeout"));
	LAPILLI_CHECK_EQ(c.read_until_closed(), 1008);
}

LAPILLI_TEST("口: WebSocket でない要求と違う道には 404") {
	Setup t;
	net::io_context ioc;
	beast::tcp_stream stream(ioc);
	tcp::resolver resolver(ioc);
	stream.connect(resolver.resolve("127.0.0.1", std::to_string(t.port)));
	bhttp::request<bhttp::empty_body> req(bhttp::verb::get, "/v1/health", 11);
	req.set(bhttp::field::host, "127.0.0.1");
	bhttp::write(stream, req);
	beast::flat_buffer buffer;
	bhttp::response<bhttp::string_body> res;
	bhttp::read(stream, buffer, res);
	LAPILLI_CHECK_EQ(res.result_int(), 404u);
	LAPILLI_CHECK_EQ(res.body(), std::string(R"({"error":"federation endpoint is WebSocket only"})"));

	Client c;
	bool refused = false;
	try {
		c.connect(t.port, "/v1/ws");
	} catch (const boost::system::system_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("口: 同じ拠点の新しい接続は古い接続を置き換え、ランナーはつながったまま") {
	Setup t;
	Client first;
	first.connect(t.port);
	first.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(first.read().text.has_value());
	first.send(claim("c-1"));
	LAPILLI_CHECK(first.read().text.has_value());
	Client second;
	second.connect(t.port);
	second.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(second.read().text.has_value());
	LAPILLI_CHECK_EQ(first.read().text.value_or("?"), error_frame("replaced", "a newer connection for this site was established"));
	LAPILLI_CHECK_EQ(first.read_until_closed(), 1000);
	LAPILLI_CHECK_EQ(t.listener->connected_count(), std::size_t{1});
	LAPILLI_CHECK(t.runner_connected("site-a"));
	second.send(claim("c-2"));
	LAPILLI_CHECK_EQ(second.read().text.value_or("?"), std::string(R"({"v":1,"type":"task-assign","request_id":"c-2","assignments":[]})"));
}

LAPILLI_TEST("口: 切れたらランナーを未接続にする。失効した拠点のタスクのフレームは台帳へ入れない") {
	Setup t;
	{
		Client c;
		c.connect(t.port);
		c.send(hello("site-b", t.token_b));
		LAPILLI_CHECK(c.read().text.has_value());
		c.send(claim("c-1"));
		LAPILLI_CHECK(c.read().text.has_value());
		LAPILLI_CHECK(t.runner_connected("site-b"));
		c.ws.close(websocket::close_code::normal);
	}
	LAPILLI_CHECK(wait_until([&] { return !t.runner_connected("site-b"); }));
	LAPILLI_CHECK(wait_until([&] { return t.listener->connected_count() == 0; }));

	Client c;
	c.connect(t.port);
	c.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(c.read().text.has_value());
	{
		Database raw = Database::open(t.path.string(), create_options());
		raw.exec("UPDATE federation_sites SET status = 'revoked' WHERE site_id = 'site-a'");
	}
	c.send(claim("c-1"));
	LAPILLI_CHECK(c.read(300ms).timed_out);
	bool known = false;
	for (const auto& r : t.ledger.runners()) known = known || r.runner_id == "site-a";
	LAPILLI_CHECK(!known);
}

LAPILLI_TEST("口: 退いた usage-report は本文を読まず、接続ごとに 1 回だけ記録する。管制から切れる") {
	Setup t;
	Client c;
	c.connect(t.port);
	c.send(hello("site-a", t.token_a));
	LAPILLI_CHECK(c.read().text.has_value());
	c.send(R"({"v":1,"type":"usage-report","weekly":{"x":1}})");
	c.send(R"({"v":1,"type":"usage-report","weekly":{"x":2}})");
	c.send(claim("c-1"));
	LAPILLI_CHECK(c.read().text.has_value());
	LAPILLI_CHECK_EQ(t.log_count("retired frame"), 1);
	t.listener->disconnect("site-a", ErrorCode::Revoked);
	LAPILLI_CHECK_EQ(c.read().text.value_or("?"), error_frame("revoked", "disconnected by hq"));
	LAPILLI_CHECK_EQ(c.read_until_closed(), 1000);
	LAPILLI_CHECK(!t.runner_connected("site-a"));
	LAPILLI_CHECK(!t.listener->send("site-a", WelcomeFrame{"x", 0}));
}
