// Domain: ana-engine
// 画面で作ったワークフローの口: 開いていないときの 404、役割、保存から実行の結果まで。要求の構造体を直接渡す。
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

struct Http {
	SurfaceBench bench;
	explicit Http(bool open = true)
		: bench([open](surface::Config& config, surface::RuntimeDeps&) {
			  if (open) config.workflow_projects = {"p1"};
			  config.roles.push_back({"owner-2", {"reviewer"}, {"p1"}});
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
	Json post(const std::string& path, const Json& body) { return ok(send("POST", path, body)); }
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
	Json read = {{"id", "read"}, {"summary", "記録を読む"}, {"ask", "build.record.read"}, {"with", {{"build", {{"input", "build"}}}, {"commit", {{"input", "commit"}}}, {"variant", {{"const", "win"}}}}}, {"maxVisits", 3},
		{"result", {{"ready", "review"}, {"pending", "failed"}}}};
	read["result"].update(ends);
	return {{"inputs", {{"build", {{"type", "id"}, {"required", true}}}, {"commit", {{"type", "commit"}, {"required", true}}}}}, {"initial", "read"},
		{"states", Json::array({read,
			{{"id", "review"}, {"summary", "人が確かめる"}, {"decision", {{"role", "reviewer"}, {"command", "この記録でよい"}, {"reason", "人が確かめてから終える"}, {"expiresMs", 86400000}}},
				{"maxVisits", 3}, {"result", {{"approved", "done"}, {"denied", "read"}, {"expired", "stopped"}}}},
			{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}, {{"id", "failed"}, {"summary", "失敗"}, {"end", "failed"}}})},
		{"criteria", Json::array()}};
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

	const auto stopped = h.post("/v1/ana/workflows/" + uid + "/stop", Json::object()).at("workflow");
	LAPILLI_CHECK_EQ(stopped.at("active").get<int>(), 0);
	start["startKey"] = "k2";
	LAPILLI_CHECK_EQ(h.refused("/v1/ana/runs", start, 404), std::string("unknown_flow"));
}
