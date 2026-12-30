// Domain: chat-platforms
// 審査の掲示: 表の形・状態の語とタグ・秘密値の伏せ方・Revisor の読み取り
#include "test_forum_fixture.hpp"

using namespace test_forum_fixture;

LAPILLI_TEST("表の形は TS 版の移行と同じ (42・43・49〜51)") {
	TempDb temp;
	auto db = temp.open();
	ensure_test_surface_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "discord_test_surfaces"), fixture().at("schema"), "schema"));
	ensure_test_surface_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "discord_test_surfaces"), fixture().at("schema"), "again"));
	auto broken = temp.open();
	broken.exec("DROP TABLE discord_test_surfaces");
	broken.exec("CREATE TABLE discord_test_surfaces (id INTEGER PRIMARY KEY, thread_id TEXT)");
	LAPILLI_CHECK_THROWS_AS(ensure_test_surface_schema(broken), TestSurfaceSchemaError);
}

LAPILLI_TEST("状態の語・状態のタグ・タグの付け替えは TS 版と同じ") {
	for (const auto& c : fixture().at("labels")) {
		const auto label = check_status_label(c.at("status").get<std::string>(), text_or_null(c.at("decisionState")));
		LAPILLI_CHECK(same(Json(label), c.at("label"), "label " + c.dump()));
	}
	LAPILLI_CHECK(same(json_array(test_forum_status_tag_names()), fixture().at("tags").at("names"), "names"));
	for (const auto& c : fixture().at("tags").at("desired")) {
		const auto tags = desired_test_forum_status_tags(c.at("status").get<std::string>(), c.at("mergeable").get<bool>());
		LAPILLI_CHECK(same(json_array(tags), c.at("tags"), "desired " + c.dump()));
	}
	for (const auto& c : fixture().at("tags").at("reconcile")) {
		Json actual;
		try {
			actual = Json{{"ids", json_array(reconcile_test_forum_tag_ids(tags_of(c.at("available")), strings_of(c.at("applied")),
									  c.at("status").get<std::string>(), c.at("mergeable").get<bool>()))}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : Json{{"ids", c.at("ids")}};
		LAPILLI_CHECK(same(actual, expected, "reconcile tags " + c.dump()));
	}
}

LAPILLI_TEST("秘密値の伏せ方は TS 版と同じ") {
	for (const auto& c : fixture().at("redact")) {
		LAPILLI_CHECK(same(Json(shared::redact_secrets(c.at("text").get<std::string>())), c.at("redacted"), "redact " + c.at("text").dump()));
	}
}

LAPILLI_TEST("Revisor の読み取り (一覧・終局・詳細) は TS 版と同じ") {
	for (const auto& c : fixture().at("client")) {
		const auto name = c.at("name").get<std::string>();
		auto state = std::make_shared<FakeRevisorState>();
		state->routes = c.at("routes");
		if (name == "open-unreachable") state->unreachable.insert(kOpenPath);
		const auto service = c.contains("service") ? (c.at("service").is_null() ? std::string("null") : c.at("service").get<std::string>()) : "default";
		const auto token = c.contains("token") ? text_or_null(c.at("token")) : std::nullopt;
		auto client = make_client(state, service, token);
		const auto kind = c.at("kind").get<std::string>();
		Json actual;
		try {
			if (kind == "open") {
				Json prs = Json::array();
				for (const auto& pr : client->list_open_local_prs()) prs.push_back(pr::open_local_pr_json(pr));
				actual = Json{{"prs", prs}};
			} else if (kind == "terminal") {
				Json prs = Json::array();
				for (const auto& pr : client->list_terminal_local_prs()) prs.push_back(pr::terminal_local_pr_json(pr));
				actual = Json{{"prs", prs}};
			} else {
				actual = Json{{"detail", pr::local_pr_detail_json(client->get_product_detail(c.at("id").get<std::string>()))}};
			}
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : c.contains("prs") ? Json{{"prs", c.at("prs")}} : Json{{"detail", c.at("detail")}};
		LAPILLI_CHECK(same(actual, expected, "client " + name));
		if (c.contains("requests")) {
			auto log = state->log;
			std::sort(log.begin(), log.end(), [](const Json& a, const Json& b) { return a.at("url").get<std::string>() < b.at("url").get<std::string>(); });
			LAPILLI_CHECK(same(log, c.at("requests"), "requests " + name));
		}
	}
}

LAPILLI_TEST("一覧の読み取りは 5 秒の間 1 回に畳み、invalidate で取り直す") {
	auto state = std::make_shared<FakeRevisorState>();
	state->routes = Json{{kTerminalPath, Json{{"pullRequests", Json::array()}}}};
	std::int64_t now = 1000;
	pr::TestWorkflowClientOptions options;
	options.find = [] { return std::optional<excubitor::Service>(revisor_service()); };
	options.fetch = fake_revisor(state);
	options.now = [&now] { return now; };
	pr::TestWorkflowClient client(std::move(options));
	client.list_terminal_local_prs();
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 1u);
	now += pr::kTestWorkflowReadCacheTtlMs + 1;
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 2u);
	client.invalidate_reads();
	client.list_terminal_local_prs();
	LAPILLI_CHECK_EQ(state->log.size(), 3u);
}

LAPILLI_TEST("詳細の読み方は TS 版と同じ") {
	for (const auto& c : fixture().at("parse_detail")) {
		Json actual;
		try {
			const auto detail = pr::parse_local_pr_detail(&c.at("input"));
			actual = Json{{"detail", detail ? pr::local_pr_detail_json(*detail) : Json(nullptr)}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		Json expected = c.contains("error") ? Json{{"error", c.at("error")}} : Json{{"detail", c.at("detail")}};
		LAPILLI_CHECK(same(actual, expected, "parse " + c.at("input").dump().substr(0, 80)));
	}
}
