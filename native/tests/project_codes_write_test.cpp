// Domain: project-code-registry
// P8 の登録簿の書き込みと登録テスト (計画の決定 54): 同じ手順を流して、応答・表・Revisor の登録が TS 版
// (native/parity/tools/project_codes_write.mjs) と同じかを見る。守り・旗・Revisor の読み書き・写し・Discord の add は C++ 版のテストで見る。
#include "http/project_code_routes.hpp"
#include "http/project_code_write_routes.hpp"
#include "notify/discord_commands.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <deque>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace {

void replace_all(std::string& text, const std::string& from, const std::string& to) {
	for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
}

//期待値の作業の根 /w を使い捨てのフォルダに読み替える (根の中かの検査は本物のファイルで行うため)
struct Workspace : TempDb {
	std::string root = std::filesystem::canonical(dir).generic_string();
	Json fixture;
	Workspace() {
		auto text = load_fixture("project_codes_write.json").dump();
		auto upper = root;
		std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
		replace_all(text, "\"/w/", "\"" + root + "/");
		replace_all(text, "\"/W/", "\"" + upper + "/");
		fixture = lapilli::json::parse(text);
		for (const auto& [path, unused] : fixture.at("repos").items()) std::filesystem::create_directories(path);
	}
};

lapilli::sqlite::Database memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	projects::ensure_project_codes_schema(db);
	return db;
}

struct Fixture {
	Workspace workspace;
	projects::ProjectCodesRepository repo{memory()};
	std::vector<pr::RepositoryRecord> records;
	std::string fail;
	std::int64_t clock = 1000;
	std::vector<deploy::ProjectCreatedEvent> notices;
	http::ProjectCodeWriteDeps deps;
	bool admin = true;

	Fixture() {
		records = pr::parse_repository_records(Json{{"repositories", workspace.fixture.at("records")}});
		deps.enabled = true;
		deps.repo = &repo;
		deps.now_ms = [this] { return clock; };
		deps.workspace_roots = [this] { return std::vector<std::string>{workspace.root}; };
		deps.inspect_repo = [this](const std::string& path) {
			const auto& found = workspace.fixture.at("repos").at(path);
			if (found.is_null()) throw std::runtime_error("not a repo");
			return checkouts::RepoContext{found[0].get<std::string>(), found[1].is_null() ? std::nullopt : std::optional(found[1].get<std::string>())};
		};
		pr::RepositoryAdmin revisor;
		revisor.list = [this] {
			if (fail == "list") throw std::runtime_error("down");
			return records;
		};
		revisor.set_workflow = [this](const pr::RepositoryRecord& record, const std::string& workflow) { find(record).workflow = workflow; };
		revisor.set_test_cases = [this](const pr::RepositoryRecord& record, const std::vector<pr::RepositoryTestCase>& cases) { find(record).test_cases = cases; };
		deps.revisor = std::move(revisor);
		deps.arm_project_notice = [this](const deploy::ProjectCreatedEvent& event) { notices.push_back(event); };
	}
	pr::RepositoryRecord& find(const pr::RepositoryRecord& record) {
		if (fail == "save") throw std::runtime_error("no");
		return *std::find_if(records.begin(), records.end(), [&](const auto& r) { return r.repository == record.repository; });
	}
	lapilli::http::ServerResponse call(const std::string& method, const std::string& path, const std::string& body = {}) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = request.target = "/v1/project-codes" + path;
		request.body = body;
		request.remote_address = "127.0.0.1";
		http::RequestContext context;
		context.admin_actor = admin ? web_sso::AdminActor::Allowed : web_sso::AdminActor::Missing;
		return http::handle_project_code_write(deps, request, context).value();
	}
	std::string error(const std::string& method, const std::string& path, const std::string& body = {}) {
		return lapilli::json::parse(call(method, path, body).body).at("error").get<std::string>();
	}
};

//Revisor の記録の形 (camelCase)
Json records_json(const std::vector<pr::RepositoryRecord>& records) {
	Json out = Json::array();
	for (const auto& record : records) {
		Json cases = Json::array();
		for (const auto& test_case : record.test_cases) {
			auto item = test_case.json();
			item["timeoutMs"] = item.at("timeout_ms");
			item.erase("timeout_ms");
			cases.push_back(std::move(item));
		}
		Json row{{"repository", record.repository}, {"rootPath", record.root_path}, {"baseRef", record.base_ref}, {"testCases", std::move(cases)}};
		if (record.workflow) row["workflow"] = *record.workflow;
		out.push_back(std::move(row));
	}
	return out;
}

Json rows_json(const projects::ProjectCodesRepository& repo) {
	Json out = Json::array();
	const auto text = [](const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); };
	for (const auto& row : repo.list()) {
		out.push_back(Json{{"code", row.code}, {"project", row.project}, {"repo_path", row.repo_path}, {"repo_origin", text(row.repo_origin)}, {"added_by", row.added_by},
			{"created_at", row.created_at}, {"updated_at", row.updated_at}, {"github_issue_workflow", static_cast<int>(row.github_issue_workflow)}, {"domain_review", static_cast<int>(row.domain_review)},
			{"ddd_enabled", static_cast<int>(row.ddd_enabled)}, {"contract_enabled", static_cast<int>(row.contract_enabled)}, {"tests_required", static_cast<int>(row.tests_required)},
			{"ontime_tests_required", static_cast<int>(row.ontime_tests_required)}, {"deploy_notify", row.deploy_notify}, {"revisor_workflow", text(row.revisor_workflow)},
			{"deploy_notification", text(row.deploy_notification)}, {"release_notification", text(row.release_notification)}, {"conflux_flow", static_cast<int>(row.conflux_flow)},
			{"public_issues", static_cast<int>(row.public_issues)}});
	}
	return out;
}

Json renames_json(const projects::ProjectCodesRepository& repo) {
	Json out = Json::array();
	for (const auto& r : repo.renames()) out.push_back(Json{{"from_code", r.from_code}, {"to_code", r.to_code}, {"renamed_at", r.renamed_at}});
	return out;
}

} // namespace

LAPILLI_TEST("登録・更新・切り替え・登録テスト・削除の応答と残る行は TS 版と同じ") {
	Fixture f;
	Json db;
	Json records;
	for (const auto& step : f.workspace.fixture.at("steps")) {
		if (step.contains("fail")) {
			f.fail = step.at("fail").is_null() ? "" : step.at("fail").get<std::string>();
			continue;
		}
		++f.clock;
		const auto label = step.at("method").get<std::string>() + " " + step.at("path").get<std::string>() + " " + (step.contains("body") ? step.at("body").dump() : "");
		const auto response = f.call(step.at("method").get<std::string>(), step.at("path").get<std::string>(), step.contains("body") ? step.at("body").dump() : "");
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
		LAPILLI_CHECK(same(lapilli::json::parse(response.body), step.at("response"), label));
		if (step.contains("db")) db = step.at("db");
		if (step.contains("records")) records = step.at("records");
		LAPILLI_CHECK(same(rows_json(f.repo), db.at("project_codes"), "rows after " + label));
		LAPILLI_CHECK(same(renames_json(f.repo), db.at("renames"), "renames after " + label));
		LAPILLI_CHECK(same(records_json(f.records), records, "records after " + label));
	}
	Json notices = Json::array();
	for (const auto& n : f.notices) notices.push_back(Json{{"repository", n.repository}, {"code", n.code}, {"project", n.project}, {"repoUrl", n.repo_url}});
	LAPILLI_CHECK(same(notices, f.workspace.fixture.at("notices"), "notices"));
}

LAPILLI_TEST("新しい登録のドメインレビューの初期値は TS 版と同じ") {
	for (const auto& entry : load_fixture("project_codes_write.json").at("seed")) {
		const auto origin = entry.at("repo_origin").is_null() ? std::nullopt : std::optional(entry.at("repo_origin").get<std::string>());
		LAPILLI_CHECK_EQ(projects::seed_domain_review(entry.at("project").get<std::string>(), origin), entry.at("seed").get<bool>());
	}
}

LAPILLI_TEST("書く口は管理トークンと旗が要り、読む口はここで取らない") {
	Fixture f;
	f.admin = false;
	LAPILLI_CHECK_EQ(f.call("POST", "", "{}").status, 401);
	LAPILLI_CHECK_EQ(f.call("DELETE", "/Cc").status, 401);
	LAPILLI_CHECK_EQ(f.call("GET", "/Cc/revisor-tests").status, 404);	//登録テストを読むのに管理トークンは要らない
	f.admin = true;
	f.deps.enabled = false;
	LAPILLI_CHECK_EQ(f.error("POST", "", "{}"), std::string("project_codes_write_disabled"));
	f.deps.enabled = true;
	LAPILLI_CHECK_EQ(f.call("PUT", "/Cc/nope", "{}").status, 404);
	f.deps.revisor.reset();
	LAPILLI_CHECK_EQ(f.error("PUT", "/Cc/revisor-workflow", "{}"), std::string("revisor_unavailable"));
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = "/v1/project-codes/admin";
	LAPILLI_CHECK(!http::handle_project_code_write(f.deps, request, {}).has_value());
	LAPILLI_CHECK(http::project_codes_need_lane(request));
	request.path = "/v1/project-codes";
	LAPILLI_CHECK(!http::project_codes_need_lane(request));
}

LAPILLI_TEST("Revisor の登録の読み書き: token は書くときだけ送り、読めない行があれば全部を断る") {
	std::vector<lapilli::http::ClientRequest> sent;
	int status = 200;
	std::string answer = R"({"repositories":[{"repository":"a/b","rootPath":"/x","baseRef":"main","testCases":[{"name":"t","command":"c","args":[],"cwd":".","timeoutMs":5}]}]})";
	std::string token = " secret-token ";
	std::int64_t now = 0;
	pr::RepositoryClientOptions options;
	options.resolve_port = [] { return 4242; };
	options.token = [&token] { return token; };
	options.now = [&now] { return now; };
	options.fetch = [&](const lapilli::http::ClientRequest& request) {
		sent.push_back(request);
		lapilli::http::ClientResponse response;
		response.status = status;
		response.body = answer;
		return response;
	};
	const auto admin = pr::repository_client(options);
	const auto records = admin.list();
	LAPILLI_CHECK_EQ(records.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(sent[0].url, std::string("http://127.0.0.1:4242/v1/repositories"));
	LAPILLI_CHECK(!lapilli::http::header_value(sent[0].headers, "authorization"));
	admin.set_workflow(records[0], "github");
	LAPILLI_CHECK_EQ(*lapilli::http::header_value(sent[1].headers, "authorization"), std::string("Bearer secret-token"));
	LAPILLI_CHECK_EQ(sent[1].body, std::string(R"({"repository":"a/b","root_path":"/x","base_ref":"main","test_cases":[{"name":"t","command":"c","args":[],"cwd":".",)"
											  R"("timeout_ms":5,"kinds":null,"runtime":false,"always":false}],"workflow":"github"})"));
	admin.set_test_cases(records[0], {});
	LAPILLI_CHECK(!lapilli::json::parse(sent[2].body).contains("workflow"));
	token.clear();
	LAPILLI_CHECK_THROWS(admin.set_workflow(records[0], "github"));
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{3});
	for (const char* broken : {"[]", R"({"repositories":[{"repository":"a/b"}]})", R"({"repositories":[{"repository":"a/b","rootPath":"/x","baseRef":"m","testCases":[],"workflow":"x"}]})",
			 R"({"repositories":[{"repository":"a/b","rootPath":"/x","baseRef":"m","testCases":[{"name":"t"}]}]})"}) {
		answer = broken;
		LAPILLI_CHECK_THROWS(admin.list());
	}
	status = 500;
	LAPILLI_CHECK_THROWS(admin.list());
	//ポートの照会で時間を使い切ったら送らない
	const auto before = sent.size();
	options.resolve_port = [&now] {
		now += 10000;
		return 4242;
	};
	LAPILLI_CHECK_THROWS(pr::repository_client(options).list());
	LAPILLI_CHECK_EQ(sent.size(), before);
}

LAPILLI_TEST("登録の写し: 古ければ裏で取り直し、書いた後は捨て、その前に出た取得の結果は使わない") {
	std::deque<std::function<void()>> jobs;
	const auto run = [&jobs] {
		while (!jobs.empty()) {
			auto job = std::move(jobs.front());
			jobs.pop_front();
			job();
		}
	};
	std::int64_t now = 1000000;
	int loads = 0;
	bool down = false;
	pr::RepositorySnapshot snapshot({[&] {
										 ++loads;
										 if (down) throw std::runtime_error("down");
										 return std::vector<pr::RepositoryRecord>{{"v/" + std::to_string(loads), "/", "main", std::nullopt, {}}};
									 },
		[&jobs](std::function<void()> job) {
			jobs.push_back(std::move(job));
			return true;
		},
		[&now] { return now; }, 30000, 300000, 1});
	LAPILLI_CHECK(!snapshot.read().has_value());	//待ち切れなければ「分からない」
	LAPILLI_CHECK(!snapshot.read().has_value());
	LAPILLI_CHECK_EQ(jobs.size(), std::size_t{1});	//取得は 1 本だけ
	run();
	LAPILLI_CHECK_EQ(snapshot.read()->at(0).repository, std::string("v/1"));
	LAPILLI_CHECK(jobs.empty());
	now += 30001;
	LAPILLI_CHECK_EQ(snapshot.read()->at(0).repository, std::string("v/1"));	//前の値をすぐ返し、裏で取り直す
	run();
	LAPILLI_CHECK_EQ(snapshot.read()->at(0).repository, std::string("v/2"));
	down = true;
	now += 300001;
	LAPILLI_CHECK(!snapshot.read().has_value());
	run();
	down = false;
	LAPILLI_CHECK(!snapshot.read().has_value());
	snapshot.invalidate();
	run();	//捨てる前に出た取得
	LAPILLI_CHECK(!snapshot.read().has_value());
	run();
	LAPILLI_CHECK(snapshot.read().has_value());
}

LAPILLI_TEST("管理の一覧は Revisor の登録を見せ、旗があれば食い違う写しを直す") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.call("POST", "", Json{{"code", "Cc"}, {"repo_path", f.workspace.root + "/Concordia"}}.dump()).status, 201);
	LAPILLI_CHECK_EQ(f.call("POST", "", Json{{"code", "Ot"}, {"repo_path", f.workspace.root + "/Other"}}.dump()).status, 201);
	f.repo.set_revisor_workflow("Ot", "github", 1);
	pr::RepositorySnapshot snapshot({[&f] { return f.records; }, [](std::function<void()> job) {
										 //その場で動かすと mutex を取ったままになるので別の糸で動かす
										 std::thread(std::move(job)).detach();
										 return true;
									 },
		[] { return std::int64_t{1}; }, 30000, 300000, 2000});
	http::ProjectCodeRouteDeps deps;
	deps.repo = &f.repo;
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = "/v1/project-codes/admin";
	const auto read = [&] { return lapilli::json::parse(http::handle_project_codes(deps, request, {})->body); };
	LAPILLI_CHECK(!read().at("revisor_available").get<bool>());
	LAPILLI_CHECK_EQ(read().at("entries")[1].at("revisor_workflow").get<std::string>(), std::string("github"));
	deps.revisor = &snapshot;
	const auto seen = read();
	LAPILLI_CHECK(seen.at("revisor_available").get<bool>());
	LAPILLI_CHECK_EQ(seen.at("entries")[0].at("revisor").dump(), std::string(R"({"registered":true,"workflow":"revisor"})"));
	LAPILLI_CHECK_EQ(seen.at("entries")[0].at("revisor_workflow").get<std::string>(), std::string("revisor"));
	LAPILLI_CHECK_EQ(seen.at("entries")[1].at("revisor").dump(), std::string(R"({"registered":false,"workflow":null})"));
	LAPILLI_CHECK(!f.repo.find_by_code("Cc")->revisor_workflow);
	deps.repair_workflow = [&f](const std::string& code, const std::optional<std::string>& workflow) { f.repo.set_revisor_workflow(code, workflow, 2); };
	read();
	LAPILLI_CHECK_EQ(*f.repo.find_by_code("Cc")->revisor_workflow, std::string("revisor"));
	LAPILLI_CHECK(!f.repo.find_by_code("Ot")->revisor_workflow);
}

LAPILLI_TEST("Discord の /project-code add は持ち主だけが使え、TS 版と同じ文で答える") {
	Fixture f;
	notify::ProjectCodeAddPorts ports;
	ports.allowed = [](const std::string& user) { return user == "1"; };
	ports.add = [&f](const Json& body) {
		const auto answer = http::register_project_code(f.deps, body);
		return notify::LocalCall{answer.status, lapilli::json::parse(answer.body)};
	};
	const auto command = notify::project_code_command([] { return std::vector<projects::ProjectCodeRow>{}; }, ports);
	LAPILLI_CHECK_EQ(command.options.size(), std::size_t{2});
	notify::InteractionContext context;
	context.user_id = "2";
	context.options = Json::array({Json{{"type", 1}, {"name", "add"},
		{"options", Json::array({Json{{"type", 3}, {"name", "code"}, {"value", " Cc "}}, Json{{"type", 3}, {"name", "repo"}, {"value", f.workspace.root + "/Concordia"}}})}}});
	LAPILLI_CHECK(command.guard(context).has_value());
	context.user_id = "1";
	LAPILLI_CHECK(!command.guard(context).has_value());
	const auto done = "`Cc` → Concordia\n" + f.workspace.root + "/Concordia";
	LAPILLI_CHECK_EQ(command.run(context).content, "✅ 登録しました: " + done);
	LAPILLI_CHECK_EQ(command.run(context).content, "✅ 登録済みです: " + done);
	LAPILLI_CHECK_EQ(f.repo.find_by_code("Cc")->added_by, std::string("discord:1"));
	context.options[0]["options"][0]["value"] = "Dd";
	LAPILLI_CHECK_EQ(command.run(context).content, std::string("⚠️ project code 登録失敗: project_code_conflict"));
	//旗が無ければ list だけ
	const auto plain = notify::project_code_command([] { return std::vector<projects::ProjectCodeRow>{}; });
	LAPILLI_CHECK_EQ(plain.options.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(plain.run(context).content, std::string(notify::kInteractionUnknownCommand));
}
