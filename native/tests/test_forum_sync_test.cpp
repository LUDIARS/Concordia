// Domain: chat-platforms
// 審査の掲示: 突き合わせの台本・閉じた投稿の一括削除
#include "test_forum_fixture.hpp"

using namespace test_forum_fixture;

LAPILLI_TEST("突き合わせの台本は TS 版と同じ (結果・面への呼び出し・警告・表の行)") {
	for (const auto& scenario : fixture().at("reconcile")) {
		const auto name = scenario.at("name").get<std::string>();
		TempDb temp;
		auto repo = repository(temp);
		auto raw = temp.open();
		for (const auto& seed : scenario.at("seed")) {
			const auto candidate = candidates_of(Json::array({seed.at("pr")})).at(0);
			std::int64_t id = 0;
			if (seed.contains("legacy") && seed.at("legacy").get<bool>()) {
				auto s = raw.prepare(
					"INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('', ?, ?, ?, ?, 'open', 5)");
				s.bind_all(candidate.repo_origin, static_cast<std::int64_t>(candidate.pr_number), candidate.head_sha,
					"seed-" + number_text(candidate.pr_number));
				s.run();
				id = raw.last_insert_rowid();
			} else {
				TestSurfaceCreate create;
				create.repo_origin = candidate.repo_origin;
				create.pr_number = static_cast<std::int64_t>(candidate.pr_number);
				create.head_sha = candidate.head_sha;
				create.repo_root_path = seed.contains("rootPath") ? seed.at("rootPath").get<std::string>() : candidate.repo_root_path;
				create.head_branch = candidate.head_branch;
				create.thread_id = "seed-" + number_text(candidate.pr_number);
				id = repo.create(create).id;
			}
			if (seed.contains("sameHash") && seed.at("sameHash").get<bool>()) {
				repo.update_content(id, candidate.head_sha, candidate.content_hash, candidate.check_status);
			}
			if (seed.contains("controls")) repo.set_controls_message_id(id, seed.at("controls").get<std::string>());
			if (seed.contains("closed")) repo.close(id, seed.at("closed").get<std::string>());
		}
		std::size_t index = 0;
		for (const auto& step : scenario.at("steps")) {
			const auto what = name + " step " + std::to_string(index++);
			const auto& input = step.at("input");
			auto state = std::make_shared<FakeRevisorState>();
			state->routes[kOpenPath] = Json{{"pullRequests", input.at("open")}};
			state->routes["/v1/repositories"] = repositories_body();
			for (const auto& [id, row] : input.at("details").items()) state->routes["/v1/local-prs/" + lapilli::url::encode_uri_component(id)] = Json{{"pullRequest", row}};
			state->routes[kTerminalPath] = input.at("terminalError").get<bool>() ? Json{{"status", 502}, {"body", Json{{"error", "upstream"}}}}
																			  : Json{{"pullRequests", input.at("terminal")}};
			auto client = make_client(state);
			const auto open = client->list_open_local_prs();
			std::vector<TestForumTerminal> terminals;
			try {
				for (const auto& t : client->list_terminal_local_prs()) terminals.push_back(terminal_of(t));
			} catch (const std::exception&) {
				terminals.clear();
			}
			auto recorder = std::make_shared<Recorder>();
			for (const auto& [key, count] : input.at("fail").items()) recorder->fail[key] = count.get<int>();
			Json warns = Json::array();
			TestForumReconcileInput reconcile;
			reconcile.candidates = build_test_forum_candidates(open);
			reconcile.terminals = terminals;
			if (!scenario.at("noTerminalDetail").get<bool>()) {
				auto* c = client.get();
				reconcile.terminal_detail = [c](const std::string& id) { return c->get_product_detail(id); };
			}
			if (!scenario.at("inScope").is_null()) {
				const auto scope = strings_of(scenario.at("inScope"));
				reconcile.in_scope = [scope](const std::string& origin) { return std::find(scope.begin(), scope.end(), origin) != scope.end(); };
			}
			reconcile.surfaces = &repo;
			reconcile.adapter = recording_adapter(recorder);
			reconcile.warn = [&warns](const std::string& message) { warns.push_back(message); };
			const auto result = reconcile_test_forum(std::move(reconcile));
			LAPILLI_CHECK(same(reconcile_result_json(result), step.at("result"), what + " result"));
			LAPILLI_CHECK(same(recorder->log, step.at("log"), what + " log"));
			LAPILLI_CHECK(same(warns, step.at("warns"), what + " warns"));
			auto check = temp.open();
			LAPILLI_CHECK(same(surface_rows(check), step.at("rows"), what + " rows"));
		}
	}
}

LAPILLI_TEST("閉じた投稿の一括削除は TS 版と同じ (本社の分だけ、記録は書き換えない)") {
	TempDb temp;
	auto repo = repository(temp);
	const auto make = [&repo](std::int64_t pr, const std::string& thread, bool close_it) {
		TestSurfaceCreate create;
		create.repo_origin = "LUDIARS/Concordia";
		create.pr_number = pr;
		create.head_sha = std::string(40, 'a');
		create.repo_root_path = "/r";
		create.head_branch = "b";
		create.thread_id = thread;
		const auto row = repo.create(create);
		if (close_it) repo.close(row.id, "merged");
	};
	make(1, "p-1", true);
	make(2, "p-2", true);
	make(3, "p-3", false);
	make(4, "p-4", true);
	make(5, "p-5", true);
	temp.open().exec(
		"INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('glab', 'x', 9, 'h', 'p-9', 'closed', 1)");
	auto d = std::make_shared<FakeDiscord>();
	d->forum = Json(nullptr);
	d->threads = Json{{"p-1", Json{{"id", "p-1"}}}, {"p-3", Json{{"id", "p-3"}}}, {"p-4", Json{{"id", "p-4"}, {"fetchError", "rate limited"}}},
		{"p-5", Json{{"id", "p-5"}, {"failDelete", true}}}};
	Json lines = Json::array();
	const auto result = purge_closed_test_threads(fake_port(d), repo, [&lines](const std::string& m) { lines.push_back(Json::array({"info", m})); },
		[&lines](const std::string& m) { lines.push_back(Json::array({"warn", m})); });
	const auto& expected = fixture().at("purge");
	LAPILLI_CHECK(same(Json{{"deleted", result.deleted}, {"missing", result.missing}, {"failed", result.failed}}, expected.at("result"), "purge result"));
	LAPILLI_CHECK(same(d->log, expected.at("log"), "purge log"));
	LAPILLI_CHECK(same(lines, expected.at("lines"), "purge lines"));
	auto check = temp.open();
	LAPILLI_CHECK_EQ(surface_rows(check).size(), 6u);
}
