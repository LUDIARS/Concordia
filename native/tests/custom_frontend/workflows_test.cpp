// Domain: custom-frontend
// 個人の画面から使うワークフローの口 (ana_workflows) を、本物の運営エンジンの組でつなぐ。
#include "ana/surface/workflow_routes.hpp"
#include "ana/surface_bench.hpp"
#include "custom_frontend/ana_workflows.hpp"
#include "session_runs_support.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia;
using lapilli::Json;

namespace {

//人が確かめ、戻されたら確かめ直すだけの流れ
Json draft() {
	return {{"project", "p1"}, {"group", "morning"}, {"title", "朝の見回り"},
		{"definition",
			{{"inputs", Json::object()}, {"initial", "look"},
				{"states", Json::array({Json{{"id", "look"}, {"summary", "人が見る"}, {"decision", {{"role", "reviewer"}, {"command", "これでよい"}, {"reason", "人が見てから終える"}, {"expiresMs", 86400000}}}, {"maxVisits", 3},
													  {"result", {{"approved", "done"}, {"denied", "look"}, {"expired", "stopped"}}}},
								   Json{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, Json{{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}})},
				{"outputs", Json::object()}, {"criteria", Json::array()}}}};
}

} // namespace

LAPILLI_TEST("個人の画面のワークフローの口は、本人の役割のまま本物の登録を使い、動かす版は変えない") {
	ana::test::SurfaceBench bench([](ana::surface::Config& config, ana::surface::RuntimeDeps&) {
		config.workflow_projects = {"p1"};
		config.roles.push_back({"editor-1", {"workflow-editor"}, {"p1"}});
	});
	const auto port = custom_frontend::ana_workflows(*bench.runtime);
	LAPILLI_CHECK_EQ(port.read("editor-1", "", "").status, 200);
	LAPILLI_CHECK_EQ(port.read("editor-1", "parts", "p1").body.at("project"), "p1");
	LAPILLI_CHECK_EQ(port.read("editor-1", "wf-none", "").status, 404);
	const auto checked = port.check("editor-1", draft());
	LAPILLI_CHECK_EQ(checked.status, 200);
	LAPILLI_CHECK_EQ(checked.body.at("problems"), Json::array());
	LAPILLI_CHECK_EQ(checked.body.at("startable"), true);
	//見るだけの人・知らない人・開いていないプロジェクト
	LAPILLI_CHECK_EQ(port.check("reviewer-1", draft()).status, 403);
	LAPILLI_CHECK_EQ(port.save("stranger", draft()).status, 403);
	auto other = draft();
	other["project"] = "p2";
	LAPILLI_CHECK_EQ(port.save("editor-1", other).status, 403);
	LAPILLI_CHECK_EQ(port.check("editor-1", Json::object()).status, 422);

	const auto saved = port.save("editor-1", draft());
	LAPILLI_CHECK_EQ(saved.status, 200);
	LAPILLI_CHECK_EQ(saved.body.at("version").at("rev"), 1);
	LAPILLI_CHECK_EQ(saved.body.at("version").at("by"), "editor-1");
	LAPILLI_CHECK_EQ(saved.body.at("workflow").at("active"), 0);	//まだ動かない
	const auto uid = saved.body.at("workflow").at("uid").get<std::string>();
	LAPILLI_CHECK_EQ(port.read("editor-1", uid, "").body.at("versions").size(), 1U);
}

LAPILLI_TEST("登録を開いていない運営エンジンでは、口も開かない") {
	ana::test::SurfaceBench bench;
	const auto port = custom_frontend::ana_workflows(*bench.runtime);
	LAPILLI_CHECK_EQ(port.read("owner-1", "", "").status, 503);
	LAPILLI_CHECK_EQ(port.save("owner-1", draft()).status, 503);
}

LAPILLI_TEST("登録した仕事に文で頼む定義も、個人の画面から調べて採用できる") {
	test::RunWorld world;
	world.ready(test::workflow_form({{"operations", Json::array({test::capture_operation({{"inputKeys", {"previous", "task"}}, {"textKeys", {"task"}}})})}}));
	ana::test::SurfaceBench bench([&world](ana::surface::Config& config, ana::surface::RuntimeDeps& deps) {
		config.workflow_projects = config.job_projects = {"p1"};
		config.unattended_jobs = true;
		config.roles.push_back({"editor-1", {"workflow-editor"}, {"p1"}});
		deps.jobs = world.ledger.get();
		deps.owner = "owner-1";
	});
	const auto port = custom_frontend::ana_workflows(*bench.runtime);
	const auto parts = port.read("editor-1", "parts", "p1").body;
	const auto& services = parts.at("actions");
	const auto job = std::ranges::find_if(services, [](const Json& part) { return part.at("subject") == "session-run.start"; });
	LAPILLI_CHECK(job != services.end());
	Json with = {{"task", {{"text", "ask"}}}};
	const auto presets = bench.runtime->job_presets();
	for (const auto& [name, value] : presets.at(0).at("with").items()) with[name] = {{"const", value}};
	auto asks = draft();
	asks["definition"]["initial"] = "work";
	asks["definition"]["texts"] = {{"ask", "朝の報告を、\n3 行にまとめて"}};
	asks["definition"]["states"] = Json::array({Json{{"id", "work"}, {"summary", "頼む"}, {"ask", "session-run.start"}, {"version", job->at("version")}, {"with", with}, {"result", {{"finished", "done"}, {"failed", "stop"}, {"cancelled", "stop"}, {"timed_out", "stop"}}}},
		Json{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, Json{{"id", "stop"}, {"summary", "止めた"}, {"end", "cancelled"}}});
	const auto checked = port.check("editor-1", asks);
	LAPILLI_CHECK_EQ(checked.status, 200);
	LAPILLI_CHECK_EQ(checked.body.at("problems"), Json::array());
	LAPILLI_CHECK_EQ(checked.body.at("notices"), Json::array());
	LAPILLI_CHECK_EQ(port.save("editor-1", asks).status, 200);
}
