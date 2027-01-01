// Domain: custom-frontend
// 個人の画面から使うワークフローの口 (ana_workflows) を、本物の運営エンジンの組でつなぐ。
#include "ana/surface/workflow_routes.hpp"
#include "ana/surface_bench.hpp"
#include "custom_frontend/ana_workflows.hpp"

#include <lapilli/test/check.hpp>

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
