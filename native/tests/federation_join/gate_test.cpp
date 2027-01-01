// Domain: federation-join
// 公開の口・人が認める画面・連合の口を、127.0.0.1 の本物の HTTP と WebSocket でつなぐ。TLS を通す試験は tests/e2e/federation_join.mjs。
#include "federation_join/world.hpp"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <chrono>
#include <functional>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;

namespace {

bool wait_until(const std::function<bool()>& ok) {
	for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10); std::chrono::steady_clock::now() < end;) {
		if (ok()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	return ok();
}

//拠点の側の接続
struct Link {
	net::io_context ioc;
	websocket::stream<beast::tcp_stream> ws{ioc};
	beast::flat_buffer buffer;
	int refused = 0;	//WebSocket にならなかった時の HTTP の状態
	lapilli::http::Headers more;	//開く時に足す見出し
	std::string caller = "192.0.2.1";	//Cloudflare が書く、外の相手の番地

	//公開の入り口には、開く時に資格を見せる
	bool open_as(std::uint16_t port, const std::string& host, const std::string& site, const std::string& token) {
		more.emplace_back("authorization", "Bearer " + token);
		more.emplace_back("x-concordia-site-id", site);
		return open(port, host);
	}

	bool open(std::uint16_t port, const std::string& host, const std::string& origin = {}, const std::string& target = "/federation/ws") {
		net::ip::tcp::resolver resolver(ioc);
		beast::get_lowest_layer(ws).connect(resolver.resolve("127.0.0.1", std::to_string(port)));
		ws.set_option(websocket::stream_base::decorator([&](websocket::request_type& request) {
			if (!origin.empty()) request.set(beast::http::field::origin, origin);
			for (const auto& [name, value] : more) request.insert(name, value);
			if (!caller.empty()) request.insert("cf-connecting-ip", caller);
		}));
		websocket::response_type response;
		beast::error_code ec;
		ws.handshake(response, host, target, ec);
		refused = ec ? static_cast<int>(response.result_int()) : 0;
		return !ec;
	}
	void send(const Json& frame) { ws.write(net::buffer(lapilli::json::stringify(frame))); }
	//次のフレーム。切れたら null
	Json read() {
		beast::get_lowest_layer(ws).expires_after(std::chrono::seconds(10));
		beast::error_code ec;
		ws.read(buffer, ec);
		if (ec) return nullptr;
		auto out = lapilli::json::parse(beast::buffers_to_string(buffer.data()));
		buffer.consume(buffer.size());
		return out;
	}
	Json hello(const std::string& site, const std::string& token) {
		send({{"v", 1}, {"type", "hello"}, {"site_id", site}, {"token", token}, {"site_version", "test"}});
		return read();
	}
	void claim(int capacity) {
		send({{"v", 1}, {"type", "task-claim"}, {"request_id", "claim-1"}, {"capacity", capacity},
			{"capabilities", {{"runner_kind", "personal"}, {"providers", {"claude"}}, {"projects", {"demo"}}, {"contracts", {"subscription"}}, {"data_class_max", "internal"}}}});
	}
};

} // namespace

LAPILLI_TEST("未登録から、申請・人の許可・受け取り・新しい接続・空き 0 の表示まで") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const Applicant dots;
	//まだ登録が無いので、つなげない
	{
		Link early;
		LAPILLI_CHECK(!early.open_as(world.ws_port, host, "dots-cloud", "no-such-token"));
		LAPILLI_CHECK_EQ(early.refused, 401);
	}
	//配る仕事が先に待っていても、申請している間は 1 件も出ない
	federation::SubmitTaskInput input;
	input.project = "demo";
	input.provider = "claude";
	input.brief = "待っている仕事";
	const auto task = world.federation->ledger().submit(input);
	//本物の HTTP で申請する
	lapilli::http::ClientRequest request;
	request.method = "POST";
	request.url = world.base + "/federation/join";
	request.headers = {{"content-type", "application/json"}, {"cf-connecting-ip", "192.0.2.1"}};
	request.body = lapilli::json::stringify(dots.body());
	const auto response = lapilli::http::fetch(request);
	LAPILLI_CHECK_EQ(response.status, 201);
	const auto applied = lapilli::json::parse(response.body);
	const auto id = applied.at("join").get<std::string>();
	LAPILLI_CHECK_EQ(applied.at("state"), "pending");
	LAPILLI_CHECK_EQ(applied.at("approveAt"), "https://cc.example/joins");
	LAPILLI_CHECK_EQ(world.status(id, dots.poll_key).body.at("state"), "pending");
	LAPILLI_CHECK_EQ(world.claim(id, dots.claim_key, dots.claim_id).status, 409);
	//人の画面には、番号を出さない
	const auto shown = world.row(id);
	LAPILLI_CHECK_EQ(shown.at("state"), "pending");
	LAPILLI_CHECK(lapilli::json::stringify(world.screen("GET", "/v1/admin/federation-joins", {}, JoinWorld::signed_in("owner-1")).body).find(applied.at("code").get<std::string>()) == std::string::npos);
	LAPILLI_CHECK_EQ(world.decide(id, "approve", {{"code", applied.at("code")}}).status, 200);
	LAPILLI_CHECK_EQ(world.status(id, dots.poll_key).body.at("state"), "approved");
	const auto given = world.claim(id, dots.claim_key, dots.claim_id);
	LAPILLI_CHECK_EQ(given.status, 200);
	LAPILLI_CHECK_EQ(given.body.at("siteId"), "dots-cloud");
	LAPILLI_CHECK_EQ(lapilli::http::header_value(given.headers, "cache-control").value_or(""), "no-store");
	const auto token = given.body.at("token").get<std::string>();
	//新しい接続
	Link link;
	LAPILLI_CHECK(link.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(link.hello("dots-cloud", token).at("type"), "welcome");
	link.claim(0);
	LAPILLI_CHECK(wait_until([&] { return world.row(id).at("capacity") == 0; }));
	const auto live = world.row(id);
	LAPILLI_CHECK(live.at("connected") == true);
	LAPILLI_CHECK(!live.at("firstConnectedAt").is_null());
	//空きがあると言っても、つなぐ事しか任せていないので、仕事は渡らない
	link.claim(8);
	LAPILLI_CHECK(wait_until([&] { return world.row(id).at("capacity") == 8; }));
	world.federation->ledger().tick();
	LAPILLI_CHECK(world.federation->ledger().get(task.task_id)->state == federation::AssignmentState::Queued);
	//鍵と資格は、記録に出ない
	const std::lock_guard lock(world.mutex);
	for (const auto& line : world.logs) {
		for (const auto& secret : {dots.poll_key, dots.claim_key, dots.claim_id, token, applied.at("code").get<std::string>()}) LAPILLI_CHECK(line.find(secret) == std::string::npos);
	}
}

LAPILLI_TEST("公開の口から出る道は 3 つだけ。名前・発信元・方法・大きさ・範囲を確かめる") {
	JoinWorld world;
	const Applicant dots;
	const auto raw = [&](const std::string& method, const std::string& path, lapilli::http::Headers headers, std::string body) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = request.target = path;
		request.headers = std::move(headers);
		request.body = std::move(body);
		request.remote_address = "127.0.0.1";
		return world.runtime->gate().handle(request).status;
	};
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const lapilli::http::Headers good{{"host", host}, {"content-type", "application/json"}, {"cf-connecting-ip", "192.0.2.1"}};
	const auto text = lapilli::json::stringify(dots.body());
	for (const char* path : {"/", "/health", "/joins", "/v1/federation", "/v1/federation/sites", "/v1/admin/federation-joins", "/v1/nexus/usage", "/federation/ws", "/federation/join/apply", "/federation/join/approve", "/federation/join/cancel", "/federation/joins"}) LAPILLI_CHECK_EQ(raw("POST", path, good, text), 404);
	LAPILLI_CHECK_EQ(raw("GET", "/federation/join", good, ""), 405);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", {{"host", "evil.example"}, {"content-type", "application/json"}}, text), 403);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", {{"host", host}, {"host", host}, {"content-type", "application/json"}}, text), 403);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", {{"host", host}, {"content-type", "application/json"}, {"origin", "https://evil.example"}}, text), 403);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", {{"host", host}, {"content-type", "text/plain"}, {"cf-connecting-ip", "192.0.2.1"}}, text), 400);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", good, std::string(kMaxJoinBody + 1, ' ')), 400);
	LAPILLI_CHECK_EQ(raw("POST", "/federation/join", good, "[]"), 400);
	const auto wrong = [&](const char* name, const Json& value) {
		world.now += 60'000;	//回数の上限に当てない
		auto body = dots.body();
		body[name] = value;
		return world.post("", body);
	};
	LAPILLI_CHECK_EQ(wrong("contract", "cc-federation-join/2").error(), "unsupported_contract");
	for (const char* scope : {"", "tasks", "connect,tasks", "admin", "*"}) LAPILLI_CHECK_EQ(wrong("scope", scope).error(), "unsupported_scope");
	LAPILLI_CHECK_EQ(wrong("scope", Json::array({"connect"})).error(), "invalid_body");
	LAPILLI_CHECK_EQ(wrong("token", "give-me").error(), "invalid_body");
	LAPILLI_CHECK_EQ(wrong("siteId", "../x").error(), "invalid_site_id");
	LAPILLI_CHECK(world.book().list().empty());
}

LAPILLI_TEST("続けざまの申請・問い合わせ・当てずっぽうは 429 で断り、待つ時間を返す。正しい相手の問い合わせは巻き込まない") {
	JoinWorld world;
	const Applicant dots;
	const auto id = world.post("", dots.body()).body.at("join").get<std::string>();
	int refused = 0;
	for (int i = 0; i < 40; ++i) refused += world.status(id, Applicant{}.poll_key).status == 429 ? 1 : 0;
	LAPILLI_CHECK_EQ(refused, 10);
	LAPILLI_CHECK_EQ(world.status(id, dots.poll_key).status, 200);
	Told last;
	for (int i = 0; i < 6; ++i) last = world.status(id, dots.poll_key);
	LAPILLI_CHECK_EQ(last.status, 429);
	LAPILLI_CHECK_EQ(lapilli::http::header_value(last.headers, "retry-after").value_or(""), "2");
	//申請は、違う番地から来ても、全員で 1 分に 6 件まで
	const auto other = [&](int i) { return world.post("", Applicant{}.body(), {{"cf-connecting-ip", "198.51.100." + std::to_string(i)}}).status; };
	for (int i = 1; i < 6; ++i) LAPILLI_CHECK_EQ(other(i), 201);
	LAPILLI_CHECK_EQ(other(6), 429);
	world.now += 10'000;
	LAPILLI_CHECK_EQ(other(7), 201);
	LAPILLI_CHECK_EQ(world.status(id, dots.poll_key).status, 200);
}

LAPILLI_TEST("認められるのは、Cernere でログインした人が同じ画面から押した時だけ") {
	JoinWorld world("org");
	const Applicant dots;
	const auto made = world.post("", dots.body()).body;
	const auto id = made.at("join").get<std::string>();
	const std::string path = "/v1/admin/federation-joins/" + id + "/approve";
	const Json code{{"code", made.at("code")}};
	const auto good = JoinWorld::signed_in("owner-1");
	const auto why = [&](const http::RequestContext& context, const lapilli::http::Headers& headers = JoinWorld::from_screen(), const std::string& remote = "203.0.113.9") {
		const auto told = world.screen("POST", path, code, context, headers, remote);
		return std::to_string(told.status) + " " + told.error();
	};
	http::RequestContext admin;	//管理トークンと loopback
	admin.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK_EQ(why(admin, {}, "127.0.0.1"), "403 cernere_login_required");
	auto tool = good;	//道具の鍵
	tool.client = "client-1";
	LAPILLI_CHECK_EQ(why(tool), "403 human_only");
	auto assistant = good;	//画面の会話の AI
	assistant.assistant = http::AssistantActor{true};
	LAPILLI_CHECK_EQ(why(assistant), "403 human_only");
	LAPILLI_CHECK_EQ(why(good, {{"origin", "https://evil.example"}, {"sec-fetch-site", "cross-site"}}), "403 same_origin_only");
	LAPILLI_CHECK_EQ(why(good, {}), "403 same_origin_only");
	LAPILLI_CHECK_EQ(why(JoinWorld::signed_in("owner-9", "other-org")), "403 other_organization");
	LAPILLI_CHECK_EQ(world.screen("POST", path, Json::object(), good).error(), "invalid_body");
	LAPILLI_CHECK_EQ(world.screen("POST", path, {{"code", "AAAA-AAAA"}}, good).error(), "wrong_code");
	LAPILLI_CHECK_EQ(world.screen("POST", path, {{"code", made.at("code")}, {"scope", "tasks"}}, good).error(), "invalid_body");
	LAPILLI_CHECK_EQ(world.book().find(id)->decided_at, 0);
	//読むのも、外のだれでもは読めない
	LAPILLI_CHECK_EQ(world.screen("GET", "/v1/admin/federation-joins", {}, http::RequestContext{}).status, 403);
	LAPILLI_CHECK_EQ(why(good), "200 ");
	LAPILLI_CHECK_EQ(world.book().find(id)->decided_by, "owner-1");
}

LAPILLI_TEST("本人だけに許す Cc では、別の管理者は、番号が合っていても認める・断る・取り消すができない") {
	std::string owner;	//まだ決まっていない
	JoinWorld world({}, [&](const std::string& user) { return !owner.empty() && user == owner; });
	const Applicant dots;
	const auto made = world.post("", dots.body()).body;
	const auto id = made.at("join").get<std::string>();
	const Json code{{"code", made.at("code")}};
	const auto decides = [&](const std::string& user) { return world.screen("GET", "/v1/admin/federation-joins", {}, JoinWorld::signed_in(user)).body.at("decides").get<bool>(); };
	const auto refused = [&](const std::string& user, const std::string& org = "org") {
		for (const auto* verb : {"approve", "deny", "revoke"}) {
			const auto told = world.screen("POST", "/v1/admin/federation-joins/" + id + "/" + verb, std::string(verb) == "approve" ? code : Json::object(), JoinWorld::signed_in(user, org));
			LAPILLI_CHECK_EQ(std::to_string(told.status) + " " + told.error(), "403 owner_only");
		}
		LAPILLI_CHECK(!decides(user));
	};
	refused("owner-1");	//決まっていない間は、だれもできない
	LAPILLI_CHECK_EQ(world.claim(id, dots.claim_key, dots.claim_id).error(), "not_approved");
	owner = "owner-1";
	refused("admin-2");
	refused("admin-2", "other-org");
	LAPILLI_CHECK(world.book().find(id)->state == State::pending);
	LAPILLI_CHECK(decides("owner-1"));
	LAPILLI_CHECK_EQ(world.decide(id, "approve", code).status, 200);
	refused("admin-2");
	LAPILLI_CHECK_EQ(world.claim(id, dots.claim_key, dots.claim_id).status, 200);
	refused("admin-2");
	LAPILLI_CHECK(world.book().find(id)->state == State::claimed);
	LAPILLI_CHECK_EQ(world.decide(id, "revoke").status, 200);
}

LAPILLI_TEST("公開の入り口では、申請から入った拠点の資格だけが使える。tailnet の側は今までどおり") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const auto office = world.sites().create("office", std::nullopt).value();
	const auto token = world.joined(Applicant{});
	{
		Link outside;
		LAPILLI_CHECK(!outside.open_as(world.ws_port, host, "office", office));
		LAPILLI_CHECK_EQ(outside.refused, 401);
	}
	{
		Link inside;
		LAPILLI_CHECK(inside.open(world.inside_port, "127.0.0.1"));
		LAPILLI_CHECK_EQ(inside.hello("office", office).at("type"), "welcome");
	}
	//別の拠点の名前では使えない
	{
		Link wrong;
		LAPILLI_CHECK(!wrong.open_as(world.ws_port, host, "office", token));
		LAPILLI_CHECK_EQ(wrong.refused, 401);
	}
	//資格を見せない・2 つ見せる・別の形で見せる
	for (const lapilli::http::Headers& more : std::vector<lapilli::http::Headers>{{}, {{"authorization", "Bearer " + token}}, {{"x-concordia-site-id", "dots-cloud"}}, {{"authorization", token}, {"x-concordia-site-id", "dots-cloud"}},
			 {{"authorization", "Bearer " + token}, {"authorization", "Bearer x"}, {"x-concordia-site-id", "dots-cloud"}}}) {
		Link link;
		link.more = more;
		link.caller = "192.0.2.2";
		LAPILLI_CHECK(!link.open(world.ws_port, host));
		LAPILLI_CHECK_EQ(link.refused, 401);
	}
	//開いた後の hello は、見せた資格と同じ拠点であること
	{
		Link other;
		LAPILLI_CHECK(other.open_as(world.ws_port, host, "dots-cloud", token));
		LAPILLI_CHECK_EQ(other.hello("office", office).at("code"), "auth_failed");
		LAPILLI_CHECK(other.read().is_null());
	}
	//名前の違う要求・ブラウザ・ほかの道は、WebSocket にしない
	for (const auto& [name, origin, target] : std::vector<std::array<std::string, 3>>{{"evil.example", "", "/federation/ws"}, {host, "https://evil.example", "/federation/ws"}, {host, "", "/ws"}, {host, "", "/federation/ws?x=1"}}) {
		Link link;
		link.more = {{"authorization", "Bearer " + token}, {"x-concordia-site-id", "dots-cloud"}};
		LAPILLI_CHECK(!link.open(world.ws_port, name, origin, target));
		LAPILLI_CHECK_EQ(link.refused, 404);
	}
	//失敗を続ける相手がいても、正しい資格は通る (同じ番地から出てくる、ほかの人でも)
	for (int i = 0; i < 12; ++i) {
		Link stranger;
		LAPILLI_CHECK(!stranger.open_as(world.ws_port, host, "dots-cloud", "wrong"));
		LAPILLI_CHECK(stranger.refused == 401 || stranger.refused == 429);
	}
	Link link;
	LAPILLI_CHECK(link.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(link.hello("dots-cloud", token).at("type"), "welcome");
}

LAPILLI_TEST("何も送らない接続が公開の入り口を埋めても、つながっている拠点と tailnet の拠点はそのまま") {
	JoinWorld world;
	world.start();
	const auto office = world.sites().create("office", std::nullopt).value();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const auto token = world.joined(Applicant{});
	Link dots;
	LAPILLI_CHECK(dots.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(dots.hello("dots-cloud", token).at("type"), "welcome");
	net::io_context ioc;
	std::vector<net::ip::tcp::socket> idle;
	for (int i = 0; i < 70; ++i) {
		idle.emplace_back(ioc);
		idle.back().connect({net::ip::make_address("127.0.0.1"), world.ws_port});
	}
	//枠を超えた接続は、読む前に切る
	char byte = 0;
	beast::error_code cut;
	idle.back().read_some(net::buffer(&byte, 1), cut);
	LAPILLI_CHECK(cut.failed());
	dots.claim(0);
	LAPILLI_CHECK(wait_until([&] { return world.federation->declared_capacity("dots-cloud") == 0; }));
	Link inside;
	LAPILLI_CHECK(inside.open(world.inside_port, "127.0.0.1"));
	LAPILLI_CHECK_EQ(inside.hello("office", office).at("type"), "welcome");
}

LAPILLI_TEST("取り消すと、その場で接続が切れ、同じ資格ではもうつながらない") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const Applicant dots;
	const auto token = world.joined(dots);
	Link link;
	LAPILLI_CHECK(link.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(link.hello("dots-cloud", token).at("type"), "welcome");
	const auto id = world.book().list().at(0).id;
	LAPILLI_CHECK_EQ(world.decide(id, "revoke").status, 200);
	LAPILLI_CHECK_EQ(link.read().at("code"), "revoked");
	LAPILLI_CHECK(link.read().is_null());
	Link again;
	LAPILLI_CHECK(!again.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(again.refused, 401);
	LAPILLI_CHECK_EQ(world.claim(id, dots.claim_key, dots.claim_id).status, 410);
	LAPILLI_CHECK_EQ(world.decide(id, "revoke").error(), "not_found_or_done");
}

LAPILLI_TEST("つなぎ直しの申請を受け取ると、前の資格の接続が切れてから、新しい資格でつながる") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const auto old_token = world.joined(Applicant{});
	Link before;
	LAPILLI_CHECK(before.open_as(world.ws_port, host, "dots-cloud", old_token));
	LAPILLI_CHECK_EQ(before.hello("dots-cloud", old_token).at("type"), "welcome");
	const Applicant next;
	const auto made = world.post("", next.body()).body;
	const auto id = made.at("join").get<std::string>();
	LAPILLI_CHECK(world.row(id).at("replaces") == true);
	LAPILLI_CHECK_EQ(world.decide(id, "approve", {{"code", made.at("code")}}).status, 200);
	LAPILLI_CHECK(world.cut.empty());
	const auto token = world.claim(id, next.claim_key, next.claim_id).body.at("token").get<std::string>();
	LAPILLI_CHECK_EQ(before.read().at("code"), "revoked");
	Link stale;
	LAPILLI_CHECK(!stale.open_as(world.ws_port, host, "dots-cloud", old_token));
	LAPILLI_CHECK_EQ(stale.refused, 401);
	Link after;
	LAPILLI_CHECK(after.open_as(world.ws_port, host, "dots-cloud", token));
	LAPILLI_CHECK_EQ(after.hello("dots-cloud", token).at("type"), "welcome");
	LAPILLI_CHECK_EQ(world.claim(id, next.claim_key, next.claim_id).error(), "already_claimed");
}

LAPILLI_TEST("やめると言えば、申請した相手だけがやめられる") {
	JoinWorld world;
	const Applicant dots;
	const auto id = world.post("", dots.body()).body.at("join").get<std::string>();
	LAPILLI_CHECK_EQ(world.post("status", {{"join", id}, {"pollKey", Applicant{}.poll_key}, {"withdraw", "yes"}}).status, 404);
	LAPILLI_CHECK_EQ(world.post("status", {{"join", id}, {"pollKey", dots.poll_key}, {"withdraw", "no"}}).status, 400);
	LAPILLI_CHECK_EQ(world.post("status", {{"join", id}, {"pollKey", dots.poll_key}, {"withdraw", "yes"}}).body.at("state"), "cancelled");
	LAPILLI_CHECK_EQ(world.post("status", {{"join", id}, {"pollKey", dots.poll_key}, {"withdraw", "yes"}}).status, 409);
}

LAPILLI_TEST("外の相手ごとに数える。1 人が続けても、ほかの相手は通る。相手の分からない要求は受けない") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const auto from = [](const std::string& address) { return lapilli::http::Headers{{"cf-connecting-ip", address}}; };
	//申請の口
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("")).status, 403);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("nobody")).status, 403);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), {{"cf-connecting-ip", "203.0.113.9"}, {"cf-connecting-ip", "203.0.113.8"}}).status, 403);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("203.0.113.9"), "10.0.0.9").status, 403);
	const auto first = world.post("", Applicant{}.body(), from("203.0.113.9"));
	LAPILLI_CHECK_EQ(first.status, 201);
	for (int i = 0; i < 2; ++i) LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("203.0.113.9")).status, 201);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("203.0.113.9")).status, 429);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("198.51.100.7")).status, 201);
	//時間がたっても、答えを待つ申請は 1 人 3 件まで
	world.now += 600'000;
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("203.0.113.9")).status, 429);
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("198.51.100.7")).status, 201);
	LAPILLI_CHECK(world.book().deny(first.body.at("join").get<std::string>(), "owner-1"));
	LAPILLI_CHECK_EQ(world.post("", Applicant{}.body(), from("203.0.113.9")).status, 201);
	//当てずっぽうも相手ごと
	int refused = 0;
	for (int i = 0; i < 40; ++i) refused += world.post("status", {{"join", "x"}, {"pollKey", "y"}}, from("203.0.113.9")).status == 429 ? 1 : 0;
	LAPILLI_CHECK_EQ(refused, 10);
	LAPILLI_CHECK_EQ(world.post("status", {{"join", "x"}, {"pollKey", "y"}}, from("198.51.100.7")).status, 404);
	//つないだ後の口
	Applicant two;
	two.site = "dots-two";
	const auto token = world.joined(two);
	const auto knock = [&](const std::string& caller, const std::string& key) {
		Link link;
		link.caller = caller;
		return link.open_as(world.ws_port, host, "dots-two", key) ? 101 : link.refused;
	};
	LAPILLI_CHECK_EQ(knock("", token), 403);
	LAPILLI_CHECK_EQ(knock("203.0.113.9, 198.51.100.7", token), 403);
	for (int i = 0; i < 5; ++i) LAPILLI_CHECK_EQ(knock("203.0.113.9", "wrong"), 401);
	LAPILLI_CHECK_EQ(knock("203.0.113.9", "wrong"), 429);
	LAPILLI_CHECK_EQ(knock("198.51.100.7", "wrong"), 401);
	LAPILLI_CHECK_EQ(knock("203.0.113.9", token), 101);	//同じ番地のほかの人が失敗していても、正しい資格は通る
	const std::lock_guard lock(world.mutex);
	for (const auto& line : world.logs) {
		for (const auto& hidden : {token, std::string("203.0.113.9"), std::string("198.51.100.7")}) LAPILLI_CHECK(line.find(hidden) == std::string::npos);
	}
}

LAPILLI_TEST("Cloudflare の都合で切れても、同じ資格でつなぎ直せる。人の許可はもう要らない") {
	JoinWorld world;
	world.start();
	const std::string host = "127.0.0.1:" + std::to_string(world.port);
	const auto token = world.joined(Applicant{});
	for (int i = 0; i < 3; ++i) {
		Link link;
		LAPILLI_CHECK(link.open_as(world.ws_port, host, "dots-cloud", token));
		LAPILLI_CHECK_EQ(link.hello("dots-cloud", token).at("type"), "welcome");
		beast::get_lowest_layer(link.ws).socket().close();	//挨拶なしで切れる
		world.now += 3'600'000;
		world.runtime->sweep();
	}
	LAPILLI_CHECK_EQ(world.book().list().size(), 1U);
}

LAPILLI_TEST("画面は、外の物を何も読まない形で出る") {
	JoinWorld world;
	const auto page = world.screen("GET", "/joins", {}, JoinWorld::signed_in("owner-1"));
	LAPILLI_CHECK_EQ(page.status, 200);
	const auto text = page.body.get<std::string>();
	LAPILLI_CHECK(text.find("接続の申請") != std::string::npos);
	LAPILLI_CHECK(text.find("innerHTML") == std::string::npos);
	LAPILLI_CHECK(lapilli::http::header_value(page.headers, "content-security-policy").value_or("").starts_with("default-src 'none'"));
}
