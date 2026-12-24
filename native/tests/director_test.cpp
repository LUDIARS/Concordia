// Domain: director-patrol
// P9 の 16 段め (計画の決定 71): Director の口・遷移・設計の承認・見回りの判定・状態カードが TS 版 (native/parity/tools/director.mjs) と同じかを見る。
// 見回りの反映・人へ上げる知らせ・台帳の状態・旗は C++ 版だけのテストで見る。
#include "app/director_runtime.hpp"
#include "http/not_ported_routes.hpp"
#include "org/registry.hpp"
#include "settings_support.hpp"
#include "teams/surfaces.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

const Json& data() {
	static const Json kData = load_fixture("director.json");
	return kData;
}

//parity と同じ並びの uuid と、手で進める時刻
struct Fake {
	std::int64_t now = data().at("start").get<std::int64_t>();
	int serial = 0;
	org::Clock clock() {
		return {[this] { return now; }, [this] {
					const auto digits = std::to_string(++serial);
					return "00000000-0000-4000-8000-" + std::string(12 - digits.size(), '0') + digits;
				}};
	}
};

lapilli::http::ServerResponse call(const http::DirectorRouteDeps& deps, const std::string& method, const std::string& target, const std::string& body = {}, bool admin = true) {
	lapilli::http::ServerRequest request;
	request.method = method;
	request.target = target;
	const auto mark = target.find('?');
	request.path = target.substr(0, mark);
	if (mark != std::string::npos) request.query = target.substr(mark + 1);
	request.body = body;
	request.remote_address = "127.0.0.1";
	http::RequestContext context;
	if (admin) context.admin_actor = web_sso::AdminActor::Allowed;
	return http::handle_director(deps, request, context).value_or(lapilli::http::ServerResponse::json(599, "null"));
}

director::CaseView view_of(const Json& row) { return {row.at("case"), row.at("steps").get<std::vector<Json>>()}; }

} // namespace

LAPILLI_TEST("口の答え・保存・知らせる条件は TS 版と同じ") {
	TempDb temp;
	Fake fake;
	auto db = temp.open();
	director::ensure_schema(db);
	org::Store store(temp.open(), director::integer_columns());
	std::vector<std::string> changed;
	director::Service service(store, fake.clock(), [&](const std::string& id) { changed.push_back(id); });
	const http::DirectorRouteDeps deps{true, &service, {}};
	for (const auto& step : data().at("routes")) {
		if (step.contains("after")) fake.now += step.at("after").get<std::int64_t>();
		for (const auto& sql : step.at("sql")) {
			std::vector<Json> params(sql.begin() + 1, sql.end());
			store.write([&](org::Tx& tx) { return tx.exec(sql.at(0).get<std::string>(), params); });
		}
		if (step.at("method") == Json("SQL")) continue;
		changed.clear();
		const auto& body = step.at("body");
		const auto name = step.at("method").get<std::string>() + " " + step.at("path").get<std::string>() + " " + body.dump().substr(0, 200);
		const auto answer = call(deps, step.at("method").get<std::string>(), "/v1/director" + step.at("path").get<std::string>(),
			step.at("raw") == Json(true) ? body.get<std::string>() : body.is_null() ? std::string() : lapilli::json::stringify(body));
		LAPILLI_CHECK_EQ(name + std::to_string(answer.status), name + std::to_string(step.at("status").get<int>()));
		LAPILLI_CHECK_EQ(name + answer.body, name + lapilli::json::stringify(step.at("answer")));
		LAPILLI_CHECK(same(Json(changed), step.at("changed"), name));
	}
	for (const auto& [table, shape] : data().at("columns").items()) LAPILLI_CHECK(same(table_shape(db, table), shape, table));
}

LAPILLI_TEST("見回りの判定・次に動かせる工程・停滞は TS 版と同じ") {
	const auto& runs = data().at("runs");
	for (const auto& scene : data().at("patrol")) {
		const auto name = scene.at("name").get<std::string>();
		std::vector<director::CaseView> cases;
		for (const auto& row : scene.at("cases")) cases.push_back(view_of(row));
		const auto actions = director::plan_patrol(cases, [&](const std::string& id) { return runs.contains(id) ? std::optional(runs.at(id).get<std::string>()) : std::nullopt; });
		LAPILLI_CHECK(same(Json(actions), scene.at("actions"), name));
		for (std::size_t i = 0; i < cases.size(); ++i) {
			const auto* next = director::next_executable(cases[i].steps);
			LAPILLI_CHECK(same(next ? next->at("id") : Json(nullptr), scene.at("next").at(i), name + " next"));
			std::size_t at = 0;
			for (const std::int64_t ticks : {0, 1, 2, 3, 9}) {
				const auto stall = director::judge_stall(cases[i].steps, ticks);
				LAPILLI_CHECK(same(Json{{"stalled", stall.stalled}, {"ticks", stall.ticks}}, scene.at("stall").at(i).at(at++), name + " stall"));
			}
		}
	}
	for (const auto& card : data().at("cards")) {
		const auto view = view_of(card);
		LAPILLI_CHECK_EQ(director::status_card(view.row, view.steps), card.at("content").get<std::string>());
	}
}

LAPILLI_TEST("旗が切なら書けず、読む口は動く。管理者でなければ読めない") {
	TempDb temp;
	Fake fake;
	app::DirectorRuntimeDeps deps;
	deps.open_db = [&] { return temp.open(); };
	deps.clock = fake.clock();
	deps.log = [](const std::string&) {};
	app::DirectorRuntime runtime(std::move(deps));
	LAPILLI_CHECK_EQ(call(runtime.routes(), "GET", "/v1/director/cases").body, std::string(R"({"cases":[]})"));
	const auto refused = call(runtime.routes(), "POST", "/v1/director/cases", "{}");
	LAPILLI_CHECK_EQ(refused.status, 503);
	LAPILLI_CHECK(refused.body.find("director_disabled") != std::string::npos);
	LAPILLI_CHECK_EQ(call({}, "GET", "/v1/director/cases").status, 503);
	LAPILLI_CHECK(call(runtime.routes(), "POST", "/v1/director/cases", "{}", false).status == 401 || call(runtime.routes(), "POST", "/v1/director/cases", "{}", false).status == 403);
	LAPILLI_CHECK(!http::not_ported_reason("/v1/director/cases"));
}

LAPILLI_TEST("見回りは済みと止まりを記録し、起動はせず、人への知らせは案件と理由ごとに 1 日 1 回。カードは 1 通を書き直す") {
	TempDb temp;
	Fake fake;
	auto db = temp.open();
	org::ensure_schema(db);
	db.exec("CREATE TABLE delegation_runs(id TEXT PRIMARY KEY, status TEXT); INSERT INTO delegation_runs VALUES ('run-ok', 'completed'), ('run-ng', 'failed');");
	org::Store org_store(temp.open());
	const auto now = std::to_string(fake.now);
	db.exec("INSERT INTO teams(id, slug, name, created_at, updated_at) VALUES ('t1', 't1', 'チーム', " + now + ", " + now + "), ('t2', 't2', 'よそ', " + now + ", " + now + ");"
			"UPDATE teams SET subsidiary_id = 'sub' WHERE id = 't2';");
	teams::save_surface(org_store, "t1", teams::kGoalSurface, "goal-1");
	teams::save_surface(org_store, "t2", teams::kGoalSurface, "goal-2");

	std::map<std::string, federation::AssignmentState> tasks{{"task-1", federation::AssignmentState::Queued}, {"task-2", federation::AssignmentState::Done}};
	std::vector<std::string> notices;
	bool reachable = false;
	Json sent = Json::array();
	int edit_status = 200;
	std::mutex mutex;
	const notify::Fetch fetch = [&](const lapilli::http::ClientRequest& request) {
		const std::lock_guard lock(mutex);
		sent.push_back(Json{{"method", request.method}, {"url", request.url}, {"content", lapilli::json::parse(request.body).at("content")}});
		lapilli::http::ClientResponse response;
		response.status = request.method == "PATCH" ? edit_status : 200;
		response.body = R"({"id":"card-)" + std::to_string(sent.size()) + R"("})";
		return response;
	};
	app::DirectorRuntimeDeps deps;
	deps.open_db = [&] { return temp.open(); };
	deps.enabled = true;
	deps.ledger_task = [&](const std::string& id) -> std::optional<federation::TaskView> {
		if (!tasks.contains(id)) return std::nullopt;
		federation::TaskView task;
		task.state = tasks.at(id);
		return task;
	};
	deps.guild.emplace(std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = "http://discord.test", .token = "t"}, fetch), "g1");
	deps.notify = [&](const std::string& text) {
		if (reachable) notices.push_back(text);
		return reachable;
	};
	deps.clock = fake.clock();
	deps.log = [](const std::string&) {};
	app::DirectorRuntime runtime(std::move(deps));
	const auto routes = runtime.routes();
	const auto make = [&](const std::string& title, const Json& steps, const char* team) {
		const auto made = lapilli::json::parse(call(routes, "POST", "/v1/director/cases", lapilli::json::stringify(Json{{"title", title}, {"goal", "g"}, {"project", "p"}, {"team_id", team}, {"steps", steps}})).body);
		return made;
	};
	const auto run_step = [](const std::string& run) { return Json{{"kind", "implement"}, {"title", "作る " + run}, {"delegation_run_id", run}}; };
	const auto made = make("本", Json::array({run_step("run-ok"), run_step("run-ng"), run_step("run-none"), run_step("task-1"), run_step("task-2"), run_step("federation:task-9"), run_step("task-gone")}), "t1");
	const auto id = made.at("case").at("id").get<std::string>();
	const auto path = "/v1/director/cases/" + id;
	const auto statuses = [&](const std::string& case_path) {
		Json out = Json::array();
		const auto detail = lapilli::json::parse(call(routes, "GET", case_path).body);
		for (const auto& step : detail.at("steps")) out.push_back(step.at("status"));
		return out;
	};
	for (const auto& step : made.at("steps")) LAPILLI_CHECK_EQ(call(routes, "PATCH", path + "/steps/" + step.at("id").get<std::string>(), R"({"status":"active"})").status, 200);
	const auto waiting = make("待ち", Json::array({Json{{"kind", "implement"}, {"title", "起動しない"}}}), "t1");
	const auto idle = make("停滞", Json::array({Json{{"kind", "review"}, {"title", "見る"}}}), "t2");

	runtime.patrol();	//管制に届かない
	LAPILLI_CHECK(same(statuses(path), Json::array({"completed", "blocked", "blocked", "active", "completed", "active", "active"}), "工程"));
	LAPILLI_CHECK(same(statuses("/v1/director/cases/" + waiting.at("case").at("id").get<std::string>()), Json::array({"pending"}), "起動しない"));
	LAPILLI_CHECK(notices.empty());
	//止まった工程は次の回では見つからないので、届かなかった知らせは覚えておいて送り直す
	reachable = true;
	runtime.patrol();
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{2});	//run-failed と run-missing
	notices.clear();
	const auto second = make("次", Json::array({run_step("run-ng"), run_step("run-ng")}), "t1");
	const auto fail = [&](std::size_t index) {
		call(routes, "PATCH", "/v1/director/cases/" + second.at("case").at("id").get<std::string>() + "/steps/" + second.at("steps").at(index).at("id").get<std::string>(), R"({"status":"active"})");
		runtime.patrol();
	};
	fail(0);
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{1});
	LAPILLI_CHECK(notices.at(0).starts_with("**Director 巡回: 判断が必要 — 次**\nstep「作る run-ng」の委託 run (run-ng) が failed"));
	LAPILLI_CHECK(notices.at(0).ends_with("(理由: run-failed / case: " + second.at("case").at("id").get<std::string>() + ")"));
	fail(1);	//同じ日の同じ理由は 1 回。見回りの 4 回めなので停滞 (t2) が加わる
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{2});
	LAPILLI_CHECK(notices.at(1).find("case「停滞」に実行可能な step が無い状態が 4 tick 続いています。") != std::string::npos);
	fake.now += 86'400'000;
	fail(0);
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{4});	//日が変われば、停滞も失敗ももう一度

	//カード: 最初は投稿し、次からは同じ投稿を書き直す。消されていれば出し直す。子会社のチームには出さない
	runtime.stop();	//見回りが裏の列に積んだカードを送り終えてから、1 枚ずつ見る
	const auto card_of = [&](const std::string& case_id) {
		runtime.update_card(case_id);
		const std::lock_guard lock(mutex);
		return sent.back();
	};
	const auto edited = card_of(id);
	LAPILLI_CHECK_EQ(edited.at("method").get<std::string>(), std::string("PATCH"));
	LAPILLI_CHECK(edited.at("url").get<std::string>().find("/channels/goal-1/messages/card-") != std::string::npos);
	LAPILLI_CHECK(edited.at("content").get<std::string>().starts_with("**本**\n■ 止まっています: 作る run-ng  (2/7 完了)"));
	edit_status = 404;
	LAPILLI_CHECK_EQ(card_of(id).at("method").get<std::string>(), std::string("POST"));
	const auto before = sent.size();
	runtime.update_card(idle.at("case").at("id").get<std::string>());
	LAPILLI_CHECK_EQ(sent.size(), before);
}
