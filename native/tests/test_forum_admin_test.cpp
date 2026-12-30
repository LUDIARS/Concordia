// Domain: chat-platforms
// 審査の掲示: 削除の受付の口とその守り・同期の間隔と 1 回分
#include "test_forum_fixture.hpp"

using namespace test_forum_fixture;

LAPILLI_TEST("削除の受付の口は TS 版と同じ (検査・202 の本文・受け付けた会社)") {
	std::vector<Json> emitted;
	http::TestForumRouteDeps deps;
	deps.enabled = true;
	deps.request_purge = [&emitted](const std::optional<std::string>& id) { emitted.push_back(opt_text(id)); };
	for (const auto& c : fixture().at("route")) {
		lapilli::http::ServerRequest request;
		request.method = "POST";
		request.path = "/v1/discord/test-forum/purge-closed";
		request.body = c.at("input").get<std::string>();
		request.remote_address = "127.0.0.1";
		const auto before = emitted.size();
		const auto response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		const auto what = "route " + request.body.substr(0, 40);
		LAPILLI_CHECK_EQ(response->status, c.at("status").get<int>());
		LAPILLI_CHECK(same(lapilli::json::parse(response->body), c.at("body"), what));
		Json got = Json::array();
		for (std::size_t i = before; i < emitted.size(); ++i) got.push_back(emitted[i]);
		Json want = Json::array();
		for (const auto& e : c.at("emitted")) want.push_back(e.at("subsidiary_id"));
		LAPILLI_CHECK(same(got, want, what + " emitted"));
	}
}

LAPILLI_TEST("削除の受付の口の守り: 公開側は 403、旗が切なら 503、POST 以外は 405、ほかの道は通さない") {
	http::TestForumRouteDeps deps;
	int called = 0;
	deps.enabled = true;
	deps.request_purge = [&called](const std::optional<std::string>&) { ++called; };
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = "/v1/discord/test-forum/purge-closed";
	request.body = R"({"subsidiary_id":null})";
	request.remote_address = "127.0.0.1";
	http::RequestContext outside;
	outside.public_side = true;
	auto response = http::handle_test_forum_admin(deps, request, outside);
	LAPILLI_CHECK(response && response->status == 403);
	request.remote_address = "10.0.0.5";
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 403);
	http::RequestContext admin;
	admin.public_side = true;
	admin.viewer.is_admin = true;
	response = http::handle_test_forum_admin(deps, request, admin);
	LAPILLI_CHECK(response && response->status == 202);
	LAPILLI_CHECK_EQ(called, 1);
	request.remote_address = "127.0.0.1";
	deps.enabled = false;
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 503);
	deps.enabled = true;
	request.method = "GET";
	response = http::handle_test_forum_admin(deps, request, http::RequestContext{});
	LAPILLI_CHECK(response && response->status == 405);
	request.path = "/v1/discord/test-forum";
	LAPILLI_CHECK(!http::handle_test_forum_admin(deps, request, http::RequestContext{}).has_value());
	LAPILLI_CHECK_EQ(called, 1);
}

LAPILLI_TEST("同期の間隔の読み方 (CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC)") {
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::nullopt), 300);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string(" ")), 300);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("0")), 0);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("-3")), 0);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("2")), 5);
	LAPILLI_CHECK_EQ(read_test_forum_reconcile_sec(std::string("90.7")), 90);
	LAPILLI_CHECK_THROWS_AS(read_test_forum_reconcile_sec(std::string("5m")), std::invalid_argument);
}

LAPILLI_TEST("同期 1 回分: 終局の一覧が読めなくても続け、上流の文は書かない。一覧が読めなければ投げる") {
	TempDb temp;
	auto repo = repository(temp);
	auto state = std::make_shared<FakeRevisorState>();
	state->routes[kOpenPath] = Json{{"pullRequests", fixture().at("candidate_source").at("pullRequests")}};
	state->routes["/v1/repositories"] = repositories_body();
	state->routes[kTerminalPath] = Json{{"status", 502}, {"body", Json{{"error", "secret path /home/x token=abc"}}}};
	auto client = make_client(state);
	auto recorder = std::make_shared<Recorder>();
	std::vector<std::string> infos;
	std::vector<std::string> warns;
	TestForumSyncDeps deps;
	deps.source = client->source();
	deps.surfaces = &repo;
	deps.adapter = recording_adapter(recorder);
	deps.info = [&infos](const std::string& m) { infos.push_back(m); };
	deps.warn = [&warns](const std::string& m) { warns.push_back(m); };
	deps.now_ms = [] { return std::int64_t{5000}; };
	const auto result = run_test_forum_sync(deps, "boot");
	LAPILLI_CHECK_EQ(result.created, static_cast<int>(fixture_candidates().size()));
	LAPILLI_CHECK_EQ(warns.size(), 1u);
	LAPILLI_CHECK_EQ(warns.at(0), std::string("test-forum boot terminal PR lookup failed; continuing without terminal status"));
	LAPILLI_CHECK_EQ(infos.size(), 1u);
	LAPILLI_CHECK(infos.at(0).rfind("test-forum boot reconcile: scanned=0 kept=0 updated=0 created=", 0) == 0);
	LAPILLI_CHECK(infos.at(0).find("terminal=0 ") != std::string::npos);
	LAPILLI_CHECK(infos.at(0).find("durationMs=0") != std::string::npos);
	state->routes[kOpenPath] = Json{{"status", 500}, {"body", Json{{"error", "boom"}}}};
	LAPILLI_CHECK_THROWS(run_test_forum_sync(deps, "periodic"));
}
