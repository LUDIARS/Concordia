// Domain: custom-frontend
// 個人の画面の専用の口と、Cc の側の画面。口は本物の HTTP (127.0.0.1) で呼ぶ。元の口 (/v1/…) と運営エンジンは偽物。
#include "custom_frontend/world.hpp"

#include <set>
#include <stdexcept>

using namespace concordia::test;

namespace {

struct Open : FrontWorld {
	Open() { (void)runtime->start(); }
};
std::string session_of(const Told& told) {
	LAPILLI_CHECK_EQ(told.status, 200);
	return told.body.at("session").get<std::string>();
}

} // namespace

LAPILLI_TEST("静的な画面: 承認された発信元からつなぎ、まとめて読み、変わった物だけを受ける") {
	Open world;
	const auto app = world.approved(Kind::site);
	const auto token = world.pass(app.id).access;
	const auto hello = world.front("connect", token, connect_ask(app.id));
	const auto session = session_of(hello);
	LAPILLI_CHECK_EQ(hello.header("access-control-allow-origin"), kOrigin);
	LAPILLI_CHECK_EQ(hello.header("access-control-allow-credentials"), "");
	LAPILLI_CHECK_EQ(hello.header("cache-control"), "no-store");
	LAPILLI_CHECK_EQ(hello.body.at("reads"), Json::array({"cards.list"}));
	LAPILLI_CHECK_EQ(hello.body.at("writes"), Json::array());
	LAPILLI_CHECK_EQ(hello.body.at("screens"), "https://cc.example");

	const auto first = world.front("sync", token, read_cards(session)).body.at("results").at(0);
	LAPILLI_CHECK_EQ(first.at("state"), "changed");
	LAPILLI_CHECK_EQ(first.at("data").at("cards").at(0).at("id"), "c1");
	const Json known{{"cards", first.at("mark")}};
	const auto same = world.front("sync", token, read_cards(session, known)).body.at("results").at(0);
	LAPILLI_CHECK_EQ(same.at("state"), "same");
	LAPILLI_CHECK(!same.contains("data"));
	LAPILLI_CHECK_EQ(world.calls.load(), 1);	//5 秒の間は、元の口へ行かない
	//元の口には、鍵で来た要求と同じ見え方で渡る
	LAPILLI_CHECK_EQ(world.seen.at(0).first.target, "/v1/control/cards");
	LAPILLI_CHECK_EQ(world.seen.at(0).second.viewer.user_id.value(), "alice");
	LAPILLI_CHECK(!world.seen.at(0).second.viewer.is_admin);
	LAPILLI_CHECK(!world.seen.at(0).second.web_identity);
	LAPILLI_CHECK_EQ(world.seen.at(0).second.client.value(), app.id);
	LAPILLI_CHECK(world.seen.at(0).second.public_side);
	LAPILLI_CHECK(world.seen.at(0).second.admin_actor == concordia::web_sso::AdminActor::Missing);

	world.now += kLocalFreshMs;
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session, known)).body.at("results").at(0).at("state"), "same");
	world.source = lapilli::http::ServerResponse::json(200, R"({"cards":[]})");
	world.now += kLocalFreshMs;
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session, known)).body.at("results").at(0).at("data").at("cards"), Json::array());
	LAPILLI_CHECK_EQ(world.calls.load(), 3);

	LAPILLI_CHECK_EQ(world.front("close", token, {{"session", session}}).body.at("closed"), true);
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session)).status, 409);
}

LAPILLI_TEST("つなぐ前の確かめ: 版・登録・承認・持ち主・来た道が合わなければ、接続は 1 つもできない") {
	Open world;
	const auto app = world.approved(Kind::site);
	const auto token = world.pass(app.id).access;
	auto old = connect_ask(app.id);
	old["contract"] = "cc-front/0";
	const auto unsupported = world.front("connect", token, old);
	LAPILLI_CHECK_EQ(unsupported.status, 409);
	LAPILLI_CHECK_EQ(unsupported.body.at("contracts"), Json::array({"cc-front/1"}));
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask("front_none")).status, 404);
	//人の画面は、あるかどうかも言わない
	const auto bobs = world.approved(Kind::site, {"cards:read"}, "bob");
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(bobs.id)).status, 404);
	//同じ人の、別の画面の資格では入れない
	const auto second = world.approved(Kind::site);
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(second.id)).body.at("error"), "wrong_route");
	//Artifact の画面にブラウザから、静的な画面に発信元なしで
	const auto art = world.approved(Kind::artifact);
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(art.id)).body.at("error"), "wrong_route");
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(app.id), "").body.at("error"), "wrong_route");
	const auto waiting = world.registered(Kind::artifact);
	const auto claude = world.pass(kConnectorClient).access;
	LAPILLI_CHECK_EQ(world.tool(claude, "front_connect", connect_ask(waiting.id)).first.at("error"), "front_waiting");
	LAPILLI_CHECK_EQ(world.tool(claude, "front_connect", connect_ask(app.id)).first.at("error"), "wrong_route");
	auto extra = connect_ask(app.id);
	extra["role"] = "admin";
	LAPILLI_CHECK_EQ(world.front("connect", token, extra).status, 400);
	LAPILLI_CHECK(world.book().connections().empty());
	LAPILLI_CHECK_EQ(world.calls.load(), 0);
}

LAPILLI_TEST("知らない発信元・Host・資格の無い要求は通らず、ほかの道は無い") {
	Open world;
	const auto app = world.approved(Kind::site);
	const auto token = world.pass(app.id).access;
	const auto evil = world.front("connect", token, connect_ask(app.id), "https://evil.example");
	LAPILLI_CHECK_EQ(evil.status, 403);
	LAPILLI_CHECK_EQ(evil.header("access-control-allow-origin"), "");
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(app.id), "null").status, 403);
	LAPILLI_CHECK_EQ(world.front("connect", "ccf_wrong", connect_ask(app.id)).status, 401);
	LAPILLI_CHECK_EQ(world.front("connect", world.pass(kConnectorClient).access, connect_ask(app.id)).status, 403);
	LAPILLI_CHECK_EQ(world.send("GET", "/front/v1/meta", "", {{"host", "other.example"}}).status, 403);
	LAPILLI_CHECK_EQ(world.send("GET", "/front/v1/meta", "", {}).body.at("contract"), "cc-front/1");
	const auto preflight = world.send("OPTIONS", "/front/v1/sync", "", {{"origin", kOrigin}, {"access-control-request-method", "POST"}});
	LAPILLI_CHECK_EQ(preflight.status, 204);
	LAPILLI_CHECK_EQ(preflight.header("access-control-allow-origin"), kOrigin);
	LAPILLI_CHECK_EQ(world.send("OPTIONS", "/front/v1/sync", "", {{"origin", "https://evil.example"}}).status, 403);
	for (const char* path : {"/", "/fronts", "/v1/admin/fronts", "/v1/control/cards", "/v1/admin/settings", "/worker/call", "/v1/federation/tasks", "/front/v1/", "/front/v1/other", "/front/v2/sync"}) LAPILLI_CHECK_EQ(world.send("GET", path, "", {{"authorization", "Bearer " + token}}).status, 404);
	LAPILLI_CHECK_EQ(world.send("POST", "/front/v1/connect", "{}", {{"content-type", "text/plain"}, {"authorization", "Bearer " + token}, {"origin", kOrigin}}).status, 400);
}

LAPILLI_TEST("許可に無い物と、人の権限が要る操作は、名前を送っても行えない") {
	Open world;
	const auto app = world.approved(Kind::site, {"cards:read", "work:write"});
	const auto token = world.pass(app.id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
	const auto read = [&](const Json& one) { return world.front("sync", token, {{"session", session}, {"reads", Json::array({one})}}); };
	LAPILLI_CHECK_EQ(read({{"key", "a"}, {"op", "loops.list"}}).body.at("error"), "grant_missing");
	LAPILLI_CHECK_EQ(read({{"key", "a"}, {"op", "work.propose"}}).body.at("error"), "operation_not_listed");
	LAPILLI_CHECK_EQ(read({{"key", "a"}, {"op", "cards.list"}, {"input", {{"state", "../../admin"}}}}).status, 400);
	LAPILLI_CHECK_EQ(read({{"key", "a b"}, {"op", "cards.list"}}).status, 400);
	LAPILLI_CHECK_EQ(world.front("sync", token, {{"session", session}, {"reads", Json::array()}}).status, 400);
	const auto act = [&](const std::string& op, const Json& input) { return world.front("act", token, {{"session", session}, {"requestId", "r-1"}, {"op", op}, {"input", input}}); };
	for (const auto& operation : concordia::interfaces::catalog()) {
		if (operation.level != concordia::interfaces::Level::Human) continue;
		LAPILLI_CHECK_EQ(act(operation.name(), Json::object()).body.at("error"), "operation_not_listed");
		world.now += 2'000;
	}
	LAPILLI_CHECK_EQ(act("workflows.draft", {{"draft", Json::object()}}).body.at("error"), "grant_missing");
	LAPILLI_CHECK_EQ(world.calls.load(), 0);
}

LAPILLI_TEST("まとめた口の写しは、画面の許可ごとに分ける。許可の多い画面の答えが、少ない画面に渡らない") {
	Open world;
	const auto wide = world.approved(Kind::site, {"events:read", "cards:read"});
	const auto narrow = world.approved(Kind::site, {"events:read"});
	const auto read = [&](const App& app) {
		const auto token = world.pass(app.id).access;
		const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
		const auto told = world.front("sync", token, {{"session", session}, {"reads", Json::array({Json{{"key", "log"}, {"op", "events.list"}, {"input", {{"after", "1-2"}, {"limit", 50}}}}})}});
		LAPILLI_CHECK_EQ(told.status, 200);
	};
	read(wide);
	read(narrow);
	LAPILLI_CHECK_EQ(world.calls.load(), 2);
	LAPILLI_CHECK_EQ(world.seen.at(0).first.target, "/v1/event-feed?after=1-2&limit=50");
	LAPILLI_CHECK_EQ(world.seen.at(0).second.client_grants, (std::vector<std::string>{"cards:read", "events:read"}));
	LAPILLI_CHECK_EQ(world.seen.at(1).second.client_grants, (std::vector<std::string>{"events:read"}));
	//同じ許可の画面は、順が違っても同じ写しを使う
	read(world.approved(Kind::site, {"cards:read", "events:read"}));
	LAPILLI_CHECK_EQ(world.calls.load(), 2);
}

LAPILLI_TEST("操作は 1 回だけ行い、同じ requestId には前の答えを返し、書いた後は新しく読む") {
	Open world;
	const auto app = world.approved(Kind::site, {"cards:read", "work:write"});
	const auto token = world.pass(app.id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
	const auto* propose = find_front_operation("work.propose");
	LAPILLI_CHECK(propose != nullptr);
	Json input = Json::object();
	for (const auto& field : propose->fields) {
		if (field.required) input[field.name] = field.schema.contains("enum") ? field.schema.at("enum").at(0) : Json("x");
	}
	(void)world.front("sync", token, read_cards(session));
	LAPILLI_CHECK_EQ(world.calls.load(), 1);
	const Json ask{{"session", session}, {"requestId", "one"}, {"op", "work.propose"}, {"input", input}};
	const auto first = world.front("act", token, ask);
	LAPILLI_CHECK_EQ(first.status, 200);
	LAPILLI_CHECK_EQ(world.calls.load(), 2);
	LAPILLI_CHECK_EQ(world.seen.at(1).first.method, "POST");
	LAPILLI_CHECK(!world.seen.at(1).second.viewer.is_admin);
	const auto again = world.front("act", token, ask);
	LAPILLI_CHECK_EQ(again.body.at("repeated"), true);
	LAPILLI_CHECK_EQ(world.calls.load(), 2);
	auto changed = ask;
	changed["op"] = "workflows.draft";
	LAPILLI_CHECK_EQ(world.front("act", token, changed).body.at("error"), "grant_missing");
	(void)world.front("sync", token, read_cards(session));
	LAPILLI_CHECK_EQ(world.calls.load(), 3);
	auto unnamed = ask;
	unnamed.erase("requestId");
	LAPILLI_CHECK_EQ(world.front("act", token, unnamed).status, 400);
}

LAPILLI_TEST("途中で落ちた操作は「分からない」と返し、行っている間の同じ requestId は待たせる") {
	Open world;
	const auto app = world.approved(Kind::site, {"cards:read", "workflows:write"});
	const auto token = world.pass(app.id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
	const auto ask = [&](const std::string& id) { return world.front("act", token, Json{{"session", session}, {"requestId", id}, {"op", "workflows.draft"}, {"input", {{"draft", {{"title", id}}}}}}); };
	world.meanwhile = [] { throw std::runtime_error("down"); };
	LAPILLI_CHECK_EQ(ask("one").body.at("error"), "unknown");
	world.meanwhile = nullptr;
	LAPILLI_CHECK_EQ(ask("one").body.at("error"), "unknown");	//勝手にやり直さない
	Told second;
	world.meanwhile = [&] { second = ask("two"); };
	LAPILLI_CHECK_EQ(ask("two").status, 200);
	LAPILLI_CHECK_EQ(second.status, 409);
	LAPILLI_CHECK_EQ(second.body.at("error"), "in_progress");
	world.meanwhile = nullptr;
	LAPILLI_CHECK_EQ(ask("two").body.at("repeated"), true);
}

LAPILLI_TEST("知らせは 1 回の大きさを抑え、残りは次の回に続きから送る") {
	FrontWorld world;
	const auto app = world.approved(Kind::site);
	const auto pass = world.book().open_pass(world.pass(app.id).access).value();
	world.source = lapilli::http::ServerResponse::json(200, lapilli::json::stringify(Json{{"cards", std::string(200'000, 'x')}}));
	Reader reader([&](const lapilli::http::ServerRequest&, const concordia::http::RequestContext&) { return world.source; }, {}, [&] { return world.now.load(); });
	Service service({.screens_url = {}, .now_ms = [&] { return world.now.load(); }, .log = {}}, world.book(), reader);
	const Caller caller{.pass = pass, .origin = kOrigin};
	const auto session = service.connect(caller, connect_ask(app.id)).body.at("session");
	Json reads = Json::array();
	for (std::size_t i = 0; i < kMaxReads; ++i) reads.push_back({{"key", "k" + std::to_string(i)}, {"op", "cards.list"}});
	auto watch = service.watch(caller, {{"session", session}, {"reads", reads}}).value();
	std::set<std::string> keys;
	std::size_t rounds = 0;
	for (auto sent = service.changes(watch); !sent.empty(); sent = service.changes(watch)) {
		LAPILLI_CHECK(lapilli::json::stringify(sent).size() <= kMaxPush + kMaxAnswer);
		for (const auto& one : sent) LAPILLI_CHECK(keys.insert(one.at("key")).second);
		++rounds;
	}
	LAPILLI_CHECK_EQ(keys.size(), kMaxReads);
	LAPILLI_CHECK_EQ(rounds, 2U);
}

LAPILLI_TEST("続けて呼び過ぎた接続だけを待たせ、元の口の呼び出しは増えない") {
	Open world;
	const auto app = world.approved(Kind::site);
	const auto token = world.pass(app.id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
	int passed = 0;
	Told last;
	for (int i = 0; i < 30; ++i) {
		last = world.front("sync", token, read_cards(session));
		if (last.status == 200) ++passed;
	}
	LAPILLI_CHECK_EQ(passed, 20);
	LAPILLI_CHECK_EQ(last.status, 429);
	LAPILLI_CHECK_EQ(last.header("retry-after"), "1");
	LAPILLI_CHECK_EQ(world.calls.load(), 1);
	world.now += 1'000;
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session)).status, 200);
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session)).status, 429);
	LAPILLI_CHECK_EQ(world.front("connect", token, connect_ask(app.id)).status, 200);
}

LAPILLI_TEST("元の口の失敗と大き過ぎる答えは、その 1 件だけの失敗になる") {
	Open world;
	const auto app = world.approved(Kind::site, {"cards:read", "workflows:read"});
	const auto token = world.pass(app.id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(app.id)));
	world.source = lapilli::http::ServerResponse::json(503, R"({"error":"cards_unavailable","detail":"x"})");
	const Json ask{{"session", session}, {"reads", Json::array({Json{{"key", "cards"}, {"op", "cards.list"}}, Json{{"key", "flows"}, {"op", "workflows.list"}}})}};
	const auto results = world.front("sync", token, ask).body.at("results");
	LAPILLI_CHECK_EQ(results.at(0).at("state"), "failed");
	LAPILLI_CHECK_EQ(results.at(0).at("error"), "cards_unavailable");
	LAPILLI_CHECK_EQ(results.at(1).at("data").at("user"), "alice");
	world.source = lapilli::http::ServerResponse::json(200, "{\"cards\":[\"" + std::string(kMaxAnswer, 'x') + "\"]}");
	world.now += kLocalFreshMs;
	LAPILLI_CHECK_EQ(world.front("sync", token, ask).body.at("results").at(0).at("error"), "answer_too_large");
}

LAPILLI_TEST("Artifact: コネクタの道具 4 つでつなぐ。資格が無ければ、ログインの場所を教える") {
	Open world;
	const auto none = world.send("POST", "/mcp", "{}", {{"content-type", "application/json"}});
	LAPILLI_CHECK_EQ(none.status, 401);
	LAPILLI_CHECK_EQ(none.header("www-authenticate"), "Bearer resource_metadata=\"" + world.base + "/.well-known/oauth-protected-resource/mcp\"");
	const auto resource = world.send("GET", "/.well-known/oauth-protected-resource/mcp", "", {}).body;
	LAPILLI_CHECK_EQ(resource.at("resource"), world.base + "/mcp");
	const auto server = world.send("GET", "/.well-known/oauth-authorization-server", "", {}).body;
	LAPILLI_CHECK_EQ(server.at("authorization_endpoint"), "https://cc.example/fronts/authorize");
	LAPILLI_CHECK_EQ(server.at("code_challenge_methods_supported"), Json::array({"S256"}));

	const auto app = world.approved(Kind::artifact, {"cards:read", "workflows:read", "workflows:write"});
	const auto token = world.pass(kConnectorClient).access;
	//静的な画面の資格では、コネクタの口に入れない
	LAPILLI_CHECK_EQ(world.mcp(world.pass(world.approved(Kind::site).id).access, Json::object()).status, 401);
	const auto hello = world.mcp(token, {{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", {{"protocolVersion", "2025-06-18"}, {"capabilities", Json::object()}, {"clientInfo", {{"name", "claude"}, {"version", "1"}}}}}});
	LAPILLI_CHECK_EQ(hello.body.at("result").at("serverInfo").at("name"), "concordia-fronts");
	LAPILLI_CHECK_EQ(world.mcp(token, {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).status, 202);
	const auto listed = world.mcp(token, {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}).body.at("result").at("tools");
	LAPILLI_CHECK_EQ(listed.size(), 4U);
	LAPILLI_CHECK_EQ(listed.at(1).at("name"), "front_sync");
	const auto [opened, failed] = world.tool(token, "front_connect", connect_ask(app.id));
	LAPILLI_CHECK(!failed);
	const auto session = opened.at("session").get<std::string>();
	LAPILLI_CHECK_EQ(world.tool(token, "front_sync", read_cards(session)).first.at("results").at(0).at("state"), "changed");
	const Json draft{{"project", "p"}, {"title", "朝の見回り"}, {"group", "g"}, {"definition", Json::object()}};
	world.checked["problems"] = Json::array({{{"path", "flow"}, {"message", "段が無い"}}});
	const auto made = world.tool(token, "front_act", {{"session", session}, {"requestId", "d1"}, {"op", "workflows.draft"}, {"input", {{"draft", draft}}}}).first;
	LAPILLI_CHECK_EQ(made.at("draft").at("state"), "open");
	LAPILLI_CHECK_EQ(made.at("problems").size(), 1U);
	LAPILLI_CHECK(world.saved.empty());
	const auto refused_one = world.tool(token, "front_act", {{"session", session}, {"requestId", "d2"}, {"op", "workflows.activate"}});
	LAPILLI_CHECK(refused_one.second);
	LAPILLI_CHECK_EQ(refused_one.first.at("status"), 403);
	LAPILLI_CHECK_EQ(world.send("GET", "/mcp", "", {{"authorization", "Bearer " + token}}).status, 405);
	LAPILLI_CHECK_EQ(world.send("POST", "/mcp", "{}", {{"content-type", "application/json"}, {"authorization", "Bearer " + token}, {"origin", "https://evil.example"}}).status, 403);
}

LAPILLI_TEST("資格の受け渡し: 本人が画面で許し、戻り先へコードを返し、口で引き換える") {
	Open world;
	const auto app = world.approved(Kind::site);
	const auto form = [&](const std::map<std::string, std::string>& more) {
		std::map<std::string, std::string> values{{"client_id", app.id}, {"redirect_uri", kBack}, {"response_type", "code"}, {"code_challenge", kChallenge}, {"code_challenge_method", "S256"}, {"state", "s&1"}};
		for (const auto& [name, value] : more) values[name] = value;
		lapilli::url::QueryList out;
		for (const auto& [name, value] : values) out.emplace_back(name, value);
		return lapilli::url::serialize_query(out);
	};
	const auto alice = FrontWorld::signed_in("alice");
	const auto page = world.screen("GET", "/fronts/authorize?" + form({}), "", alice);
	LAPILLI_CHECK_EQ(page.status, 200);
	LAPILLI_CHECK(page.text.find("わたしの画面") != std::string::npos);
	LAPILLI_CHECK(page.text.find("cards:read") != std::string::npos);
	LAPILLI_CHECK(page.header("content-security-policy").find("form-action 'self' " + kOrigin) != std::string::npos);
	LAPILLI_CHECK(page.header("content-security-policy").find("frame-ancestors 'none'") != std::string::npos);
	//no-referrer の画面から form を送ると、ブラウザは Origin: null を付け、本人の操作も断ってしまう
	LAPILLI_CHECK_EQ(page.header("referrer-policy"), "same-origin");
	const auto allowed = world.screen("POST", "/fronts/authorize", form({{"answer", "allow"}}), alice);
	LAPILLI_CHECK_EQ(allowed.status, 303);
	const auto where = lapilli::url::parse(allowed.header("location")).value();
	LAPILLI_CHECK_EQ(where.origin(), kOrigin);
	const auto query = lapilli::url::parse_query(where.search.substr(1));
	LAPILLI_CHECK_EQ(lapilli::url::query_get(query, "state").value(), "s&1");
	LAPILLI_CHECK_EQ(lapilli::url::query_get(query, "iss").value(), world.base);
	const lapilli::url::QueryList swap{{"grant_type", "authorization_code"}, {"client_id", app.id}, {"redirect_uri", kBack}, {"code_verifier", kVerifier}, {"code", lapilli::url::query_get(query, "code").value()}};
	const lapilli::http::Headers browser{{"content-type", "application/x-www-form-urlencoded"}, {"origin", kOrigin}};
	const auto issued = world.send("POST", "/oauth/token", lapilli::url::serialize_query(swap), browser);
	LAPILLI_CHECK_EQ(issued.status, 200);
	LAPILLI_CHECK_EQ(issued.body.at("token_type"), "Bearer");
	LAPILLI_CHECK_EQ(issued.body.at("expires_in"), 900);
	LAPILLI_CHECK_EQ(issued.header("access-control-allow-origin"), kOrigin);
	LAPILLI_CHECK_EQ(world.send("POST", "/oauth/token", lapilli::url::serialize_query(swap), browser).body.at("error"), "invalid_grant");
	const auto token = issued.body.at("access_token").get<std::string>();
	(void)session_of(world.front("connect", token, connect_ask(app.id)));
	const auto renewed = world.send("POST", "/oauth/token", lapilli::url::serialize_query({{"grant_type", "refresh_token"}, {"client_id", app.id}, {"refresh_token", issued.body.at("refresh_token").get<std::string>()}}), browser);
	LAPILLI_CHECK_EQ(renewed.status, 200);
	LAPILLI_CHECK_EQ(world.send("POST", "/oauth/revoke", "token=" + renewed.body.at("access_token").get<std::string>(), browser).status, 200);
	LAPILLI_CHECK_EQ(world.front("connect", renewed.body.at("access_token").get<std::string>(), connect_ask(app.id)).status, 401);
	LAPILLI_CHECK(world.book().connections().empty());

	//やめる・合わない
	LAPILLI_CHECK(world.screen("POST", "/fronts/authorize", form({{"answer", "deny"}}), alice).header("location").find("error=access_denied") != std::string::npos);
	LAPILLI_CHECK(world.screen("GET", "/fronts/authorize?" + form({{"code_challenge_method", "plain"}}), "", alice).header("location").find("error=invalid_request") != std::string::npos);
	for (const auto& more : std::vector<std::map<std::string, std::string>>{{{"redirect_uri", "https://evil.example/"}}, {{"client_id", "front_none"}}, {{"client_id", kConnectorClient}}}) {
		const auto told = world.screen("GET", "/fronts/authorize?" + form(more), "", alice);
		LAPILLI_CHECK_EQ(told.status, 400);
		LAPILLI_CHECK_EQ(told.header("location"), "");
	}
	LAPILLI_CHECK_EQ(world.screen("GET", "/fronts/authorize?" + form({}), "", FrontWorld::signed_in("bob")).status, 400);
	//ログインしていない・別のサイトから押させた
	LAPILLI_CHECK_EQ(world.screen("GET", "/fronts/authorize?" + form({}), "", {}).status, 403);
	LAPILLI_CHECK_EQ(world.screen("POST", "/fronts/authorize", form({{"answer", "allow"}}), alice, {{"origin", "https://evil.example"}, {"sec-fetch-site", "cross-site"}}).status, 403);
	LAPILLI_CHECK_EQ(world.screen("POST", "/fronts/authorize", form({{"answer", "allow"}}), alice, {}).status, 403);
	LAPILLI_CHECK_EQ(world.screen("GET", "/fronts/authorize?" + form({{"client_id", kConnectorClient}, {"redirect_uri", kConnectorCallback}, {"resource", world.base + "/mcp"}}), "", alice).status, 200);
}

LAPILLI_TEST("サーバ側のある画面: 画面の鍵だけでは何も読めず、許した本人の範囲だけを読む") {
	Open world;
	const auto app = world.approved(Kind::relay, {"cards:read"}, "alice", true);
	const auto key = world.admin("/" + app.id + "/key", Json::object(), "alice").body.at("key").get<std::string>();
	const lapilli::http::Headers server{{"content-type", "application/x-www-form-urlencoded"}};
	const auto swap = [&](const std::string& user, const std::string& secret) {
		lapilli::url::QueryList form{{"grant_type", "authorization_code"}, {"client_id", app.id}, {"redirect_uri", kBack}, {"code_verifier", kVerifier}, {"code", world.book().new_code({.user = user, .client = app.id, .redirect = kBack, .challenge = kChallenge})}};
		if (!secret.empty()) form.emplace_back("client_secret", secret);
		return world.send("POST", "/oauth/token", lapilli::url::serialize_query(form), server);
	};
	LAPILLI_CHECK_EQ(swap("alice", "").status, 401);
	LAPILLI_CHECK_EQ(swap("alice", key + "x").status, 401);
	LAPILLI_CHECK_EQ(world.front("connect", key, connect_ask(app.id), "").status, 401);
	const auto alice = swap("alice", key).body.at("access_token").get<std::string>();
	const auto bob = swap("bob", key).body.at("access_token").get<std::string>();
	const auto of_alice = session_of(world.front("connect", alice, connect_ask(app.id), ""));
	const auto of_bob = session_of(world.front("connect", bob, connect_ask(app.id), ""));
	LAPILLI_CHECK_EQ(world.front("sync", alice, read_cards(of_alice), "").status, 200);
	LAPILLI_CHECK_EQ(world.front("sync", bob, read_cards(of_bob), "").status, 200);
	LAPILLI_CHECK_EQ(world.calls.load(), 2);	//写しは人ごと
	LAPILLI_CHECK_EQ(world.seen.at(0).second.viewer.user_id.value(), "alice");
	LAPILLI_CHECK_EQ(world.seen.at(1).second.viewer.user_id.value(), "bob");
	//人の接続に、別の人の資格では入れない。ブラウザからの直接も断る
	LAPILLI_CHECK_EQ(world.front("sync", bob, read_cards(of_alice), "").status, 409);
	LAPILLI_CHECK_EQ(world.front("connect", alice, connect_ask(app.id)).status, 403);
}

LAPILLI_TEST("管理者の画面: だれが何をつないでいるかを見せ、切断と停止がすぐ効く") {
	Open world;
	const auto registered = world.admin("", {{"name", "朝の画面"}, {"kind", "site"}, {"origin", kOrigin}, {"redirect", kBack}, {"grants", {"cards:read"}}}, "alice");
	LAPILLI_CHECK_EQ(registered.status, 200);
	const auto id = registered.body.at("front").at("id").get<std::string>();
	LAPILLI_CHECK_EQ(registered.body.at("front").at("state"), "waiting");
	LAPILLI_CHECK_EQ(registered.body.at("front").at("owner"), "alice");
	LAPILLI_CHECK_EQ(world.admin("/" + id + "/approve").status, 200);
	LAPILLI_CHECK_EQ(world.admin("/" + id + "/approve").status, 404);
	const auto token = world.pass(id).access;
	const auto session = session_of(world.front("connect", token, connect_ask(id)));
	const auto art = world.approved(Kind::artifact);
	(void)world.tool(world.pass(kConnectorClient).access, "front_connect", connect_ask(art.id));
	auto view = world.view();
	LAPILLI_CHECK_EQ(view.at("connections").size(), 2U);
	const auto shown = [&](const std::string& front) {
		for (const auto& one : view.at("connections")) {
			if (one.at("front") == front) return one;
		}
		return Json();
	};
	LAPILLI_CHECK_EQ(shown(id).at("user"), "alice");
	LAPILLI_CHECK_EQ(shown(id).at("name"), "朝の画面");
	LAPILLI_CHECK_EQ(shown(id).at("origin"), kOrigin);
	LAPILLI_CHECK_EQ(shown(id).at("state"), "recent");
	LAPILLI_CHECK_EQ(shown(id).at("selfDeclared"), false);
	LAPILLI_CHECK_EQ(shown(art.id).at("selfDeclared"), true);
	LAPILLI_CHECK_EQ(shown(id).at("grants"), Json::array({"cards:read"}));
	LAPILLI_CHECK(lapilli::json::stringify(view).find("ccf_") == std::string::npos);
	LAPILLI_CHECK(lapilli::json::stringify(view).find(session) == std::string::npos);

	LAPILLI_CHECK_EQ(world.admin("/connections/" + shown(id).at("id").get<std::string>() + "/disconnect").status, 200);
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(session)).status, 409);
	const auto next = session_of(world.front("connect", token, connect_ask(id)));
	LAPILLI_CHECK_EQ(world.admin("/" + id + "/stop").status, 200);
	LAPILLI_CHECK_EQ(world.front("sync", token, read_cards(next)).status, 403);	//発信元ごと閉じる
	LAPILLI_CHECK_EQ(world.admin("/people/revoke", {{"user", "alice"}}).body.at("ended"), 1);
	view = world.view();
	LAPILLI_CHECK(view.at("connections").empty());
	LAPILLI_CHECK(view.at("people").empty());
	LAPILLI_CHECK_EQ(view.at("ended").size(), 3U);
}

LAPILLI_TEST("管理者の口は、ログインした人が同じオリジンの画面から押した時だけ書ける") {
	FrontWorld world;
	const auto app = world.registered(Kind::artifact);
	const auto path = "/v1/admin/fronts/" + app.id + "/approve";
	const auto admin = FrontWorld::signed_in("admin");
	LAPILLI_CHECK_EQ(world.screen("POST", path, "", admin, {{"origin", "https://evil.example"}, {"sec-fetch-site", "cross-site"}}).status, 403);
	LAPILLI_CHECK_EQ(world.screen("POST", path, "", admin, {}).status, 403);
	concordia::http::RequestContext token;	//管理トークンだけの道具
	token.admin_actor = concordia::web_sso::AdminActor::Allowed;
	token.viewer.is_admin = true;
	LAPILLI_CHECK_EQ(world.screen("POST", path, "", token).status, 403);
	LAPILLI_CHECK_EQ(world.screen("GET", "/v1/admin/fronts", "", token).status, 200);
	auto key = admin;
	key.client = "client";
	LAPILLI_CHECK_EQ(world.screen("GET", "/v1/admin/fronts", "", key).status, 403);
	LAPILLI_CHECK_EQ(world.screen("POST", path, "", key).status, 403);
	auto assistant = admin;
	assistant.assistant = concordia::http::AssistantActor{.reads_pages = true};
	LAPILLI_CHECK_EQ(world.screen("POST", path, "", assistant).status, 403);
	LAPILLI_CHECK_EQ(world.screen("GET", "/v1/admin/fronts", "", {}).status, 403);
	LAPILLI_CHECK(world.book().app(app.id)->state == AppState::waiting);
	const auto page = world.screen("GET", "/fronts", "", admin);
	LAPILLI_CHECK_EQ(page.status, 200);
	LAPILLI_CHECK(page.header("content-security-policy").find("unsafe") == std::string::npos);
	LAPILLI_CHECK(page.text.find("個人の画面") != std::string::npos);
}

LAPILLI_TEST("下書きは、採用した人の名前で新しい版になる。直す所があれば採用できない") {
	Open world;
	const auto app = world.approved(Kind::artifact, {"workflows:read", "workflows:write"});
	const auto token = world.pass(kConnectorClient).access;
	const auto session = world.tool(token, "front_connect", connect_ask(app.id)).first.at("session").get<std::string>();
	const auto propose = [&](const std::string& title) {
		return world.tool(token, "front_act", {{"session", session}, {"requestId", "r-" + std::to_string(title.size())}, {"op", "workflows.draft"}, {"input", {{"draft", {{"title", title}, {"project", "p"}}}}}}).first.at("draft").at("id").get<std::string>();
	};
	const auto id = propose("a");
	LAPILLI_CHECK_EQ(propose("a"), id);
	world.checked["startable"] = false;
	LAPILLI_CHECK_EQ(world.admin("/drafts/" + id + "/adopt").body.at("error"), "has_problems");
	LAPILLI_CHECK(world.saved.empty());
	world.checked["startable"] = true;
	LAPILLI_CHECK_EQ(world.admin("/drafts/" + id + "/adopt").body.at("uid"), "wf-1");
	LAPILLI_CHECK_EQ(world.saved.size(), 1U);
	LAPILLI_CHECK_EQ(world.saved.at(0).first, "admin");
	LAPILLI_CHECK_EQ(world.saved.at(0).second.at("title"), "a");
	LAPILLI_CHECK_EQ(world.admin("/drafts/" + id + "/adopt").status, 404);
	const auto other = propose("bb");
	LAPILLI_CHECK_EQ(world.admin("/drafts/" + other + "/decline").status, 200);
	const auto listed = world.tool(token, "front_sync", {{"session", session}, {"reads", Json::array({Json{{"key", "d"}, {"op", "workflows.drafts"}}})}}).first.at("results").at(0).at("data").at("drafts");
	LAPILLI_CHECK_EQ(listed.size(), 2U);
	LAPILLI_CHECK_EQ(world.view().at("drafts").size(), 2U);
}
