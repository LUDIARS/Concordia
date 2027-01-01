// Domain: ana-engine
// 画面で作ったワークフローの口: 開いていないときの 404、役割、保存から実行の結果まで。要求の構造体を直接渡す。
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"
#include "session_runs_support.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

struct Http {
	SurfaceBench bench;
	explicit Http(bool open = true, session_runs::Ledger* jobs = nullptr)
		: bench([open, jobs](surface::Config& config, surface::RuntimeDeps& deps) {
			  if (open) config.workflow_projects = {"p1"};
			  if (jobs != nullptr) {
				  config.job_projects = {"p1"};
				  config.unattended_jobs = true;
				  deps.jobs = jobs;
				  deps.owner = "owner-1";
			  }
			  config.roles.push_back({"owner-2", {"reviewer"}, {"p1"}});
			  config.roles.push_back({"editor-1", {"workflow-editor"}, {"p1"}});
			  config.roles.push_back({"publisher-1", {"workflow-publisher"}, {"p1"}});
			  config.roles.push_back({"everywhere-1", {"operator"}, {"*"}});
		  }) {}

	ServerResponse send(const std::string& method, const std::string& target, const std::optional<Json>& body = std::nullopt, const std::string& owner = "owner-1") {
		ServerRequest request;
		request.method = method;
		request.target = target;
		const auto mark = target.find('?');
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		if (body) {
			request.body = body->dump();
			request.headers = {{"host", "cc.test"}, {"sec-fetch-site", "same-origin"}, {"content-type", "application/json"}};
		}
		http::RequestContext context;
		if (!owner.empty()) context.admin_actor = web_sso::AdminActor::Allowed;
		return surface::handle(*bench.runtime, {config::Mode::solo, owner.empty() ? "owner-1" : owner}, request, context);
	}
	Json get(const std::string& target) { return ok(send("GET", target)); }
	Json post(const std::string& path, const Json& body, const std::string& owner = "owner-1") { return ok(send("POST", path, body, owner)); }
	static Json ok(const ServerResponse& response) {
		if (response.status != 200) throw lapilli::test::Failure("status " + std::to_string(response.status) + ": " + response.body);
		return lapilli::json::parse(response.body);
	}
	std::string refused(const std::string& path, const Json& body, int status, const std::string& owner = "owner-1") {
		const auto response = send("POST", path, body, owner);
		if (response.status != status) throw lapilli::test::Failure("status " + std::to_string(response.status) + ": " + response.body);
		return lapilli::json::parse(response.body).at("error");
	}
};

//ビルドの記録を読み、人が確かめる。戻されたら読み直す
Json definition() {
	const Json ends = {{"failed", "failed"}, {"cancelled", "stopped"}, {"timed_out", "failed"}};
	Json read = {{"id", "read"}, {"summary", "記録を読む"}, {"ask", "build.record.read"}, {"version", "1.0.0"}, {"with", {{"build", {{"input", "build"}}}, {"commit", {{"input", "commit"}}}, {"variant", {{"const", "win"}}}}}, {"maxVisits", 3},
		{"result", {{"ready", "review"}, {"pending", "failed"}}}};
	read["result"].update(ends);
	return {{"inputs", {{"build", {{"type", "id"}, {"required", true}}}, {"commit", {{"type", "commit"}, {"required", true}}}}}, {"initial", "read"},
		{"states", Json::array({read,
			{{"id", "review"}, {"summary", "人が確かめる"}, {"decision", {{"role", "reviewer"}, {"command", "この記録でよい"}, {"reason", "人が確かめてから終える"}, {"expiresMs", 86400000}}},
				{"maxVisits", 3}, {"result", {{"approved", "done"}, {"denied", "read"}, {"expired", "stopped"}}}},
			{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}, {{"id", "failed"}, {"summary", "失敗"}, {"end", "failed"}}})},
		{"outputs", {{"record", {{"type", "uint"}, {"required", true}, {"from", {{"ref", "seq"}}}}}, {"build", {{"type", "id"}, {"required", true}, {"from", {{"input", "build"}}}}}}}, {"criteria", Json::array()}};
}
Json draft() { return {{"project", "p1"}, {"group", "release"}, {"title", "記録の確認"}, {"definition", definition()}}; }

} // namespace

LAPILLI_TEST("closed unless the config opens it") {
	Http h(false);
	for (const char* path : {"/v1/ana/workflows", "/v1/ana/workflows/parts?project=p1", "/v1/ana/workflows/wf-1"}) LAPILLI_CHECK_EQ(h.send("GET", path).status, 404);
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", draft(), 404), std::string("not_found"));
	LAPILLI_CHECK(h.send("GET", "/ana/workflows").body.contains("const cc = false;"));
	Http open;
	LAPILLI_CHECK(open.send("GET", "/ana/workflows").body.contains("const cc = true;"));
	const auto page = open.send("GET", "/ana/workflows");
	LAPILLI_CHECK(std::ranges::any_of(page.headers, [](const auto& header) { return header.first == "content-security-policy" && header.second.contains("connect-src 'self'"); }));
}

LAPILLI_TEST("who may change a workflow") {
	Http h;
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", draft(), 403, ""), std::string("identity_required"));
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", draft(), 403, "owner-2"), std::string("forbidden"));	//判断の役割だけでは変えられない
	auto other = draft();
	other["project"] = "p2";
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", other, 403, "operator-2"), std::string("forbidden"));	//開いていないプロジェクト
	const auto uid = h.post("/v1/ana/workflows", draft()).at("workflow").at("uid").get<std::string>();
	const auto version = h.get("/v1/ana/workflows/" + uid).at("versions").at(0);
	const Json which = {{"rev", 1}, {"digest", version.at("digest")}};
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows/" + uid + "/activate", which, 403, "owner-2"), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows/" + uid + "/stop", Json::object(), 403, "operator-2"), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.send("GET", "/v1/ana/workflows/" + uid + "/activate").status, 405);
	LAPILLI_CHECK_EQ(h.send("GET", "/v1/ana/workflows/wf-none").status, 404);
}

LAPILLI_TEST("parts say what can be used and why not") {
	Http h;
	const auto parts = h.get("/v1/ana/workflows/parts?project=p1");
	LAPILLI_CHECK(parts.at("roles") == Json::array({"operator", "reviewer"}));
	bool read = false;
	for (const auto& action : parts.at("actions")) {
		if (action.at("subject") != "build.record.read") continue;
		read = action.at("usable").get<bool>() && action.at("needs").contains("build") && !action.at("writes").get<bool>();
	}
	LAPILLI_CHECK(read);
	LAPILLI_CHECK_EQ(h.send("GET", "/v1/ana/workflows/parts?project=p2").status, 422);
}

LAPILLI_TEST("check names the step that does not fit") {
	Http h;
	LAPILLI_CHECK(h.post("/v1/ana/workflows/check", draft()).at("startable").get<bool>());
	auto bad = draft();
	bad["definition"]["states"][0]["with"].erase("build");
	const auto found = h.post("/v1/ana/workflows/check", bad);
	LAPILLI_CHECK(!found.at("startable").get<bool>());
	LAPILLI_CHECK_EQ(found.at("problems").at(0).at("path").get<std::string>(), std::string("flow.read.with"));
	LAPILLI_CHECK(h.get("/v1/ana/workflows").at("workflows").empty());	//調べただけでは残らない
}

LAPILLI_TEST("a job that is not registered is said so before it is started") {
	concordia::test::RunWorld world;
	world.ready();
	Http h(true, world.ledger.get());
	const auto preset = h.bench.runtime->job_presets().at(0).at("with");
	const auto job = [&preset](const Json& bend) {
		Json with = Json::object();
		for (const auto& [name, value] : preset.items()) with[name] = {{"const", bend.value(name, value)}};
		return Json{{"project", "p1"}, {"group", "jobs"}, {"title", bend.empty() ? "登録どおり" : "登録に無い"}, {"definition", {{"inputs", Json::object()}, {"initial", "work"}, {"criteria", Json::array()},
			{"states", Json::array({{{"id", "work"}, {"summary", "動かす"}, {"ask", "session-run.start"}, {"version", "1.1.0"}, {"with", with}, {"result", {{"finished", "done"}, {"failed", "stop"}, {"cancelled", "stop"}, {"timed_out", "stop"}}}},
				{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stop"}, {"summary", "止めた"}, {"end", "cancelled"}}})}}}};
	};
	const auto notices = [&h](const Json& body) {
		const auto found = h.post("/v1/ana/workflows/check", body);
		LAPILLI_CHECK(found.at("startable").get<bool>());	//登録は後から足せるので、保存は止めない
		return found.at("notices");
	};
	LAPILLI_CHECK(notices(job(Json::object())).empty());
	LAPILLI_CHECK(notices(draft()).empty());
	for (const auto& bend : {Json{{"target", "unbound"}}, Json{{"version", "999"}}, Json{{"workflow", "other"}}}) LAPILLI_CHECK_EQ(notices(job(bend)).at(0).at("path").get<std::string>(), std::string("flow.work"));
	//動かす版にした後の一覧にも出る。登録を止めると、登録どおりだった物にも出る
	const auto publish = [&h](const Json& body) {
		const auto saved = h.post("/v1/ana/workflows", body);
		return h.post("/v1/ana/workflows/" + saved.at("workflow").at("uid").get<std::string>() + "/activate", {{"rev", 1}, {"digest", saved.at("version").at("digest")}}).at("workflow");
	};
	LAPILLI_CHECK_EQ(publish(job({{"target", "unbound"}})).at("notices").size(), std::size_t{1});
	const auto good = publish(job(Json::object()));
	LAPILLI_CHECK(good.at("notices").empty());
	LAPILLI_CHECK_EQ(world.human("workflows/studio-shot/state", Json{{"enabled", false}}).status, 200);
	for (const auto& entry : h.get("/v1/ana/workflows").at("workflows")) LAPILLI_CHECK_EQ(entry.at("notices").size(), std::size_t{1});
}

LAPILLI_TEST("the screen says when a job would not take what the step gives it") {
	concordia::test::RunWorld world;
	world.ready(concordia::test::workflow_form({{"operations", Json::array({concordia::test::capture_operation({{"inputKeys", {"previous", "task"}}}),
		concordia::test::capture_operation({{"operation", "longer"}, {"inputKeys", {"previous", "task"}}, {"textKeys", {"task"}}})})}}));
	Http h(true, world.ledger.get());
	auto preset = h.bench.runtime->job_presets().at(0);
	LAPILLI_CHECK_EQ(preset.at("inputs"), Json::array({"previous", "task"}));
	const auto notice = [&](const Json& texts, const Json& more) {
		Json with = more;
		for (const auto& [name, value] : preset.at("with").items()) with[name] = {{"const", value}};
		const Json end = {{"finished", "done"}, {"failed", "stop"}, {"cancelled", "stop"}, {"timed_out", "stop"}};
		const auto found = h.post("/v1/ana/workflows/check", {{"project", "p1"}, {"group", "jobs"}, {"title", "頼む"}, {"definition", {{"inputs", Json::object()}, {"initial", "work"}, {"criteria", Json::array()}, {"texts", texts},
			{"states", Json::array({{{"id", "work"}, {"summary", "動かす"}, {"ask", "session-run.start"}, {"version", "1.1.0"}, {"with", with}, {"result", end}},
				{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stop"}, {"summary", "止めた"}, {"end", "cancelled"}}})}}}});
		LAPILLI_CHECK(found.at("startable").get<bool>());
		return found.at("notices").empty() ? std::string() : found.at("notices").at(0).at("message").get<std::string>();
	};
	const Json task = {{"task", {{"text", "ask"}}}};
	LAPILLI_CHECK_EQ(notice({{"ask", "足す"}}, task), std::string());
	LAPILLI_CHECK(notice(Json::object(), Json::object()).starts_with("頼みの文がまだ無い"));
	LAPILLI_CHECK(notice({{"ask", std::string(12000, 'x')}}, task).starts_with("頼みの文を、いまの台帳は受けない"));
	preset = h.bench.runtime->job_presets().back();
	LAPILLI_CHECK_EQ(notice({{"ask", std::string(12000, 'x')}}, task), std::string());	//長い文を許した登録
	preset = h.bench.runtime->job_presets().at(0);
	LAPILLI_CHECK(notice({{"ask", "足す"}}, {{"task", {{"text", "ask"}}}, {"item", {{"const", "one"}}}}).starts_with("この登録は、対象 (item)を受けない"));
}

LAPILLI_TEST("from the screen to a finished run") {
	Http h;
	const auto saved = h.post("/v1/ana/workflows", draft());
	const auto uid = saved.at("workflow").at("uid").get<std::string>();
	const auto digest = saved.at("version").at("digest").get<std::string>();
	Json start = {{"project", "p1"}, {"flow", uid}, {"flowDigest", digest}, {"startKey", "k1"}, {"title", "b7 の確認"}, {"inputs", {{"build", "b7"}, {"commit", kBuildCommit}}}};
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", start, 404), std::string("unknown_flow"));
	LAPILLI_CHECK(h.post("/v1/ana/workflows/" + uid + "/activate", {{"rev", 1}, {"digest", digest}}).at("workflow").at("startable").get<bool>());

	auto unseen = start;
	unseen.erase("flowDigest");
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", unseen, 422), std::string("invalid_input"));
	auto elsewhere = start;
	elsewhere["project"] = "p2";
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", elsewhere, 403, "operator-2"), std::string("forbidden"));

	const auto run = h.post("/v1/ana/runs", start).at("run").at("id").get<std::string>();
	LAPILLI_CHECK(h.post("/v1/ana/runs", start).at("existing").get<bool>());	//二度押しても 1 件
	h.bench.runtime->tick();
	for (const auto choice : {DecisionChoice::deny, DecisionChoice::allow}) {	//1 度戻してから許す
		LAPILLI_CHECK(h.bench.answer(choice) != AnswerOutcome::forbidden);
		h.bench.runtime->tick();
	}
	const auto view = h.get("/v1/ana/runs/" + run);
	LAPILLI_CHECK_EQ(view.at("run").at("status").get<std::string>(), std::string("completed"));
	LAPILLI_CHECK_EQ(view.at("steps").at(0).at("visits").get<int>(), 2);	//読む段を 2 周した

	LAPILLI_CHECK_EQ(view.at("outputs").size(), std::size_t{2});
	LAPILLI_CHECK_EQ(view.at("outputs").at(0).at("value").get<std::string>(), std::string("b7"));

	//同じ版と同じ入力で、もう一度
	LAPILLI_CHECK(view.at("canReplay").get<bool>());
	const auto path = "/v1/ana/runs/" + run + "/again";
	const auto again = h.post(path, {{"startKey", "r1"}});
	LAPILLI_CHECK_EQ(h.post(path, {{"startKey", "r1"}}).at("run").at("id"), again.at("run").at("id"));
	const auto second = h.get("/v1/ana/runs/" + again.at("run").at("id").get<std::string>());
	LAPILLI_CHECK_EQ(second.at("run").at("replayOf").get<std::string>(), run);
	LAPILLI_CHECK_EQ(h.bench.run(second.at("run").at("id")).inputs, h.bench.run(run).inputs);
	LAPILLI_CHECK(second.at("outputs").empty());	//終わるまで出力は無い
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs/" + second.at("run").at("id").get<std::string>() + "/again", {{"startKey", "r2"}}, 409), std::string("not_possible_now"));
	LAPILLI_CHECK_EQ(h.refused(path, {{"startKey", "r3"}}, 403, "owner-2"), std::string("forbidden"));

	const auto stopped = h.post("/v1/ana/workflows/" + uid + "/stop", Json::object()).at("workflow");
	LAPILLI_CHECK_EQ(stopped.at("active").get<int>(), 0);
	start["startKey"] = "k2";
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", start, 404), std::string("unknown_flow"));
	LAPILLI_CHECK_EQ(h.refused(path, {{"startKey", "r4"}}, 409), std::string("version_changed"));
}

LAPILLI_TEST("editing, publishing, starting and answering are different roles") {
	Http h;
	const auto saved = h.post("/v1/ana/workflows", draft(), "editor-1");
	const auto uid = saved.at("workflow").at("uid").get<std::string>();
	const Json which = {{"rev", 1}, {"digest", saved.at("version").at("digest")}};
	LAPILLI_CHECK(saved.at("workflow").at("canEdit").get<bool>() && !saved.at("workflow").at("canPublish").get<bool>() && !saved.at("workflow").at("canStart").get<bool>());
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows/" + uid + "/activate", which, 403, "editor-1"), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", draft(), 403, "publisher-1"), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.post("/v1/ana/workflows/" + uid + "/activate", which, "publisher-1").at("workflow").at("active").get<int>(), 1);
	const Json start = {{"project", "p1"}, {"flow", uid}, {"flowDigest", which.at("digest")}, {"startKey", "k1"}, {"title", "b7"}, {"inputs", {{"build", "b7"}, {"commit", kBuildCommit}}}};
	for (const char* who : {"editor-1", "publisher-1", "owner-2"}) LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", start, 403, who), std::string("forbidden"));
}

LAPILLI_TEST("the version of each part is part of the definition") {
	Http h;
	auto older = draft();
	older["definition"]["states"][0]["version"] = "1.0.9";
	const auto found = h.post("/v1/ana/workflows/check", older);
	LAPILLI_CHECK_EQ(found.at("problems").at(0).at("path").get<std::string>(), std::string("flow.read.version"));
	auto bare = draft();
	bare["definition"]["states"][0].erase("version");
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/workflows", bare, 422), std::string("invalid_input"));
	auto wrong = draft();
	wrong["definition"]["outputs"]["record"]["type"] = "commit";
	LAPILLI_CHECK_EQ(h.post("/v1/ana/workflows/check", wrong).at("problems").at(0).at("path").get<std::string>(), std::string("flow.outputs.record"));
}

LAPILLI_TEST("管制ビューの中身は、全部のプロジェクトを運営する人だけに返し、受けていなければ無いと言う") {
	Http http;
	for (const auto* person : {"", "owner-1", "owner-2", "publisher-1"}) LAPILLI_CHECK_EQ(http.send("GET", "/v1/ana/control", std::nullopt, person).status, 403);
	const auto view = Http::ok(http.send("GET", "/v1/ana/control", std::nullopt, "everywhere-1"));
	LAPILLI_CHECK(view.at("mirror").is_null() && view.at("harness").is_null() && view.at("reviews").empty());
}
