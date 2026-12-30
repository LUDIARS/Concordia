// Domain: http-interface
// HTTP の口 (受入条件 5: notify の中身は読み直しの合図にだけなる)
#include "app/health.hpp"
#include "control_cards/schema.hpp"
#include "http/routes.hpp"
#include "hub_fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using lapilli::Json;
using lapilli::http::ServerRequest;

namespace {

struct Fixture {
	hub::HubConfig config;
	hub::NullCardSink sink;
	hub::HubBoard board;
	hub::NotifyThrottle throttle;
	std::vector<std::string> refreshed;
	std::int64_t now = test::kObservedMs;
	http::Routes routes;

	Fixture()
		: config(make_config()), board(config, sink), throttle({"actio", "revisor"}), routes(make_deps()) {}

	static hub::HubConfig make_config() {
		hub::HubConfig c;
		c.services.push_back(hub::HubServiceConfig{.code = "actio", .name = "Actio", .base_url = "http://a.test", .token_env = std::nullopt, .token = std::string("k-actio")});
		c.services.push_back(hub::HubServiceConfig{.code = "revisor", .name = "Revisor", .base_url = "http://r.test", .token_env = std::nullopt, .token = std::nullopt});
		return c;
	}

	http::RouteDeps make_deps() {
		http::RouteDeps deps;
		deps.mode = config::ModeDecision{config::Mode::solo, std::string("owner")};
		deps.board = &board;
		deps.throttle = &throttle;
		deps.refresh = [this](const std::string& code) { refreshed.push_back(code); };
		deps.clock = [this] { return now; };
		deps.notify_tokens = {{"actio", "k-actio"}};
		deps.hub_services = 2;
		deps.viewer = [](const ServerRequest& request) {
			//テストだけの見る人。P5 で Cernere の認証に置き換える
			hub::Viewer viewer;
			viewer.user_id = request.header("x-test-user");
			return viewer;
		};
		return deps;
	}
};

ServerRequest request(std::string method, std::string path, std::string body = {}) {
	ServerRequest r;
	r.method = std::move(method);
	r.path = path;
	r.target = std::move(path);
	r.body = std::move(body);
	return r;
}

Json body_of(const lapilli::http::ServerResponse& response) {
	return lapilli::json::parse(response.body);
}

} // namespace

LAPILLI_TEST("GET /v1/health はモードと実装を返す") {
	Fixture f;
	const auto response = f.routes.handle(request("GET", "/v1/health"));
	LAPILLI_CHECK_EQ(response.status, 200);
	const Json body = body_of(response);
	LAPILLI_CHECK_EQ(body["mode"].get<std::string>(), std::string("solo"));
	LAPILLI_CHECK_EQ(body["runtime"].get<std::string>(), std::string("native"));
	LAPILLI_CHECK_EQ(body["hubServices"].get<int>(), 2);
	LAPILLI_CHECK_EQ(f.routes.handle(request("POST", "/v1/health")).status, 405);
	LAPILLI_CHECK_EQ(f.routes.handle(request("GET", "/v1/nope")).status, 404);
}

LAPILLI_TEST("GET /api/health と /health は ok・service・version だけを返し、版は Excubitor が渡したもの") {
	Fixture f;
	for (const char* path : {"/api/health", "/health"}) {
		const auto response = f.routes.handle(request("GET", path));
		LAPILLI_CHECK_EQ(response.status, 200);
		LAPILLI_CHECK(body_of(response) == Json({{"ok", true}, {"service", "concordia"}, {"version", "unknown"}}));
		LAPILLI_CHECK_EQ(f.routes.handle(request("HEAD", path)).status, 200);
		LAPILLI_CHECK_EQ(f.routes.handle(request("POST", path)).status, 405);
	}
	const auto given = [](std::optional<std::string> value) {
		return app::running_version([value](const char* name) { return std::string(name) == "EXCUBITOR_SERVICE_VERSION" ? value : std::nullopt; });
	};
	LAPILLI_CHECK_EQ(given("3.2.0"), std::string("3.2.0"));
	LAPILLI_CHECK_EQ(given(" "), std::string("unknown"));
	LAPILLI_CHECK_EQ(given(std::nullopt), std::string("unknown"));
	LAPILLI_CHECK_EQ(app::liveness_json("3.2.0")["version"].get<std::string>(), std::string("3.2.0"));
}

LAPILLI_TEST("GET /v1/hub/services は見る人で owner 付きを絞る") {
	Fixture f;
	Json value = test::sample_status();
	value["attention"][0]["owner"] = "owner-1";
	f.board.record("actio", hub::ReadOutcome{std::get<hub::HubStatus>(hub::validate_hub_status(value)), {}}, f.now);
	const auto anonymous = body_of(f.routes.handle(request("GET", "/v1/hub/services")));
	LAPILLI_CHECK_EQ(anonymous["services"][0]["attention"].size(), std::size_t{0});
	auto as_owner = request("GET", "/v1/hub/services");
	as_owner.headers.emplace_back("x-test-user", "owner-1");
	LAPILLI_CHECK_EQ(body_of(f.routes.handle(as_owner))["services"][0]["attention"].size(), std::size_t{1});
}

LAPILLI_TEST("POST /v1/hub/notify は鍵が合えば読み直しを頼み、中身は使わない") {
	Fixture f;
	auto notify = request("POST", "/v1/hub/notify", R"({"service":"actio","state":"blocked","summary":"ignored"})");
	notify.headers.emplace_back("x-hub-token", "k-actio");
	const auto response = f.routes.handle(notify);
	LAPILLI_CHECK_EQ(response.status, 202);
	LAPILLI_CHECK((f.refreshed == std::vector<std::string>{"actio"}));
	//表には何も書かれていない (読み直すまで unreachable のまま)
	LAPILLI_CHECK(f.board.display_state("actio", f.now) == hub::DisplayState::unreachable);
	//10 秒以内の 2 回目は間引く
	LAPILLI_CHECK_EQ(f.routes.handle(notify).status, 429);
	f.now += 10'000;
	LAPILLI_CHECK_EQ(f.routes.handle(notify).status, 202);
}

LAPILLI_TEST("鍵が違う・鍵のないサービス・知らないサービスは 401 で、違いを明かさない") {
	Fixture f;
	auto wrong = request("POST", "/v1/hub/notify", R"({"service":"actio"})");
	wrong.headers.emplace_back("x-hub-token", "nope");
	LAPILLI_CHECK_EQ(f.routes.handle(wrong).status, 401);
	auto no_token = request("POST", "/v1/hub/notify", R"({"service":"revisor"})");
	no_token.headers.emplace_back("x-hub-token", "anything");
	LAPILLI_CHECK_EQ(f.routes.handle(no_token).status, 401);
	auto unknown = request("POST", "/v1/hub/notify", R"({"service":"ghost"})");
	unknown.headers.emplace_back("x-hub-token", "k-actio");
	LAPILLI_CHECK_EQ(f.routes.handle(unknown).status, 401);
	LAPILLI_CHECK(f.refreshed.empty());
}

LAPILLI_TEST("合図の本体が壊れていれば 400、大きすぎれば 413") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.routes.handle(request("POST", "/v1/hub/notify", "nope")).status, 400);
	LAPILLI_CHECK_EQ(f.routes.handle(request("POST", "/v1/hub/notify", R"({"service":1})")).status, 400);
	LAPILLI_CHECK_EQ(f.routes.handle(request("POST", "/v1/hub/notify", std::string(2000, ' '))).status, 413);
	LAPILLI_CHECK_EQ(f.routes.handle(request("GET", "/v1/hub/notify")).status, 405);
}

LAPILLI_TEST("GET /v1/control/cards は DB が無ければ 503") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.routes.handle(request("GET", "/v1/control/cards")).status, 503);
	LAPILLI_CHECK_EQ(f.routes.handle(request("POST", "/v1/control/cards")).status, 405);
}

LAPILLI_TEST("GET /v1/control/cards は TS 版と同じ形で、owner 付きは見える人にだけ") {
	Fixture f;
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository repo(std::move(db));
	control_cards::CardSourceItem shared_item;
	shared_item.source_kind = "hub:actio";
	shared_item.source_key = "task:1";
	shared_item.summary = "みんなの要件";
	repo.open("c1", shared_item, 10);
	auto mine = shared_item;
	mine.source_key = "run:1";
	mine.summary = "持ち主だけ";
	mine.owner_user_id = "owner-1";
	repo.open("c2", mine, 10);
	auto done = shared_item;
	done.source_key = "task:2";
	repo.open("c3", done, 10);
	repo.close("c3", "source_resolved", 20);

	auto deps = f.make_deps();
	deps.cards = &repo;
	const http::Routes routes(std::move(deps));
	auto list = [&routes](const std::string& target, const char* user = nullptr) {
		auto r = request("GET", "/v1/control/cards");
		r.target = target;
		const auto q = target.find('?');
		if (q != std::string::npos) r.query = target.substr(q + 1);
		if (user != nullptr) r.headers.emplace_back("x-test-user", user);
		const auto response = routes.handle(r);
		LAPILLI_CHECK_EQ(response.status, 200);
		return body_of(response);
	};
	const Json anonymous = list("/v1/control/cards");
	LAPILLI_CHECK_EQ(anonymous["cards"].size(), std::size_t{1});
	LAPILLI_CHECK_EQ(anonymous["cards"][0]["id"].get<std::string>(), std::string("c1"));
	LAPILLI_CHECK_EQ(anonymous["cards"][0]["state"].get<std::string>(), std::string("open"));
	LAPILLI_CHECK(anonymous["cards"][0]["closed_at"].is_null());
	LAPILLI_CHECK_EQ(anonymous["discarded_count"].get<int>(), 0);
	LAPILLI_CHECK_EQ(list("/v1/control/cards", "owner-1")["cards"].size(), std::size_t{2});
	LAPILLI_CHECK_EQ(list("/v1/control/cards?state=closed")["cards"].size(), std::size_t{1});
	LAPILLI_CHECK_EQ(list("/v1/control/cards?x=1&state=all", "owner-1")["cards"].size(), std::size_t{3});
	LAPILLI_CHECK_EQ(list("/v1/control/cards?state=discarded")["cards"].size(), std::size_t{0});
	//知らない値は既定 (open)
	LAPILLI_CHECK_EQ(list("/v1/control/cards?state=bogus")["cards"].size(), std::size_t{1});
}

LAPILLI_TEST("タスク台帳: 投入は 201、一覧と 1 件の取得、待ちの理由、不正な投入は 400、台帳なしは 503 (TS 版 federation.test.ts)") {
	Fixture f;
	std::vector<std::string> sent;
	federation::TaskLedger ledger(federation::TaskLedgerDeps{
		[&sent](const std::string& id, const federation::Frame&) { sent.push_back(id); return true; },
		{},
		[] { return std::int64_t{1000}; },
		[](std::string_view) { return std::string("t-1"); },
		federation::kTaskLeaseMs,
	});
	auto deps = f.make_deps();
	deps.tasks = &ledger;
	const http::Routes routes(std::move(deps));
	const auto local = [](ServerRequest r) {
		r.remote_address = "127.0.0.1";
		return r;
	};
	http::RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	const auto post = [&](const http::Routes& target, const Json& body) {
		return target.handle(local(request("POST", "/v1/federation/tasks", lapilli::json::stringify(body))), manager);
	};
	const Json base{{"project", "demo"}, {"provider", "claude"}, {"data_class", "internal"}, {"untrusted_input", false}, {"brief", "直して"}};

	const auto created = post(routes, base);
	LAPILLI_CHECK_EQ(created.status, 201);
	const Json body = body_of(created);
	LAPILLI_CHECK(body["ok"] == true);
	LAPILLI_CHECK(body["task"]["taskId"] == "t-1" && body["task"]["state"] == "queued" && body["task"]["stage"] == "review" && body["task"]["project"] == "demo");
	LAPILLI_CHECK(created.body.find("直して") == std::string::npos);

	const Json list = body_of(routes.handle(local(request("GET", "/v1/federation/tasks"))));
	LAPILLI_CHECK_EQ(list["tasks"].size(), std::size_t{1});
	LAPILLI_CHECK(list["runners"] == Json::array());
	const auto one = routes.handle(local(request("GET", "/v1/federation/tasks/t-1")));
	LAPILLI_CHECK_EQ(one.status, 200);
	LAPILLI_CHECK(body_of(one)["runners"] == Json::array());
	LAPILLI_CHECK_EQ(routes.handle(local(request("GET", "/v1/federation/tasks/nope"))).status, 404);

	Json bad = base;
	bad["data_class"] = "secret";
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	bad = base;
	bad["extra"] = 1;
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	bad = base;
	bad["brief"] = std::string(8001, 'x');
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	bad = base;
	bad["brief"] = "   ";
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	LAPILLI_CHECK_EQ(routes.handle(local(request("POST", "/v1/federation/tasks", "{broken")), manager).status, 400);
	//手元からでも、管理トークンが無ければ積めない。読むのは今までどおり
	http::RequestContext tokenless;
	tokenless.admin_actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(routes.handle(local(request("POST", "/v1/federation/tasks", lapilli::json::stringify(base))), tokenless).status, 401);
	LAPILLI_CHECK_EQ(ledger.list().size(), std::size_t{1});
	//個人情報は、渡してよいという返事を付けて積める。だれの返事かは証明から決める。ほかの区分には付けられない
	bad = base;
	bad["approval"] = "渡してよい";
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	bad["data_class"] = "personal-data";
	bad["approved_by"] = "someone";
	LAPILLI_CHECK_EQ(post(routes, bad).status, 400);
	bad.erase("approved_by");
	federation::TaskLedger fresh(federation::TaskLedgerDeps{
		[](const std::string&, const federation::Frame&) { return false; }, {}, [] { return std::int64_t{1000}; },
		[](std::string_view) { return std::string("t-2"); }, federation::kTaskLeaseMs});
	auto fresh_deps = f.make_deps();
	fresh_deps.tasks = &fresh;
	const auto approved = post(http::Routes(std::move(fresh_deps)), bad);
	LAPILLI_CHECK_EQ(approved.status, 201);
	LAPILLI_CHECK(body_of(approved)["task"]["approval"]["scope"] == "data");
	LAPILLI_CHECK(body_of(approved)["task"]["approval"]["cardId"].get<std::string>().starts_with("task-submit:"));
	LAPILLI_CHECK_EQ(post(f.routes, base).status, 503);
	LAPILLI_CHECK(sent.empty());
}

LAPILLI_TEST("タスク台帳: loopback 以外は 403、作業の段での投入、違うメソッドは 405") {
	Fixture f;
	federation::TaskLedger ledger(federation::TaskLedgerDeps{
		[](const std::string&, const federation::Frame&) { return false; }, {}, [] { return std::int64_t{1000}; },
		[](std::string_view) { return std::string("t-1"); }, federation::kTaskLeaseMs});
	auto deps = f.make_deps();
	deps.tasks = &ledger;
	const http::Routes routes(std::move(deps));
	auto remote = request("GET", "/v1/federation/tasks");
	remote.remote_address = "192.168.1.5";
	LAPILLI_CHECK_EQ(routes.handle(remote).status, 403);
	auto mapped = request("POST", "/v1/federation/tasks",
		R"({"project":" demo ","provider":"claude","data_class":"public","untrusted_input":true,"brief":"b","stage":"work"})");
	mapped.remote_address = "::ffff:127.0.0.1";
	http::RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	const auto created = routes.handle(mapped, manager);
	LAPILLI_CHECK_EQ(created.status, 201);
	LAPILLI_CHECK(body_of(created)["task"]["stage"] == "work" && body_of(created)["task"]["project"] == "demo" && body_of(created)["task"]["untrustedInput"] == true);
	auto del = request("DELETE", "/v1/federation/tasks/t-1");
	del.remote_address = "127.0.0.1";
	LAPILLI_CHECK_EQ(routes.handle(del).status, 405);

	//cloudflared は同じ機械から来る: 接続元が loopback でも公開側なら断り、管理者 (SSO で通った owner / admin・管理トークン) は通す
	auto tunneled = request("GET", "/v1/federation/tasks");
	tunneled.remote_address = "127.0.0.1";
	http::RequestContext public_side;
	public_side.public_side = true;
	LAPILLI_CHECK_EQ(routes.handle(tunneled, public_side).status, 403);
	http::RequestContext admin = public_side;
	admin.viewer.user_id = "u1";
	admin.viewer.is_admin = true;
	LAPILLI_CHECK_EQ(routes.handle(tunneled, admin).status, 200);
	http::RequestContext token_admin;
	token_admin.viewer.is_admin = true;
	LAPILLI_CHECK_EQ(routes.handle(remote, token_admin).status, 200);
}
