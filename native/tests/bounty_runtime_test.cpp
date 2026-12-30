// Domain: bug-bounty
// バグバウンティの組み立て (計画の決定 64): 連合のタスク台帳・Nexus の観測・設定の表・配備の知らせとのつなぎ。
#include "app/bounty_runtime.hpp"
#include "deploy/runtime.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;
using namespace concordia::federation;

namespace {

std::string observation(const std::string& run, const std::string& state, const Json& more = Json::object()) {
	Json row{{"schemaVersion", 1}, {"eventId", "ev-" + run}, {"source", "nexus"}, {"provider", "claude-code"}, {"environment", "pc"}, {"nativeSessionId", run},
		{"observedAt", "2026-12-14T10:00:00.000Z"}, {"revision", 1}, {"state", state}, {"projectKey", "Cf"}};
	row.update(more);
	return lapilli::json::stringify(row);
}

struct Setup {
	TempDb files;
	std::vector<TaskAssignment> assigned;
	int counter = 0;
	std::unique_ptr<TaskLedger> ledger;
	std::unique_ptr<projects::ProjectCodesRepository> projects;
	std::unique_ptr<settings::ConfigTables> config;
	shared::SecretBox secret = box();
	nexus::ObservationStore observations;
	std::vector<Json> actio_calls;
	std::unique_ptr<app::BountyRuntime> runtime;

	Setup() {
		TaskLedgerDeps deps;
		deps.send = [this](const std::string&, const Frame& frame) {
			if (const auto* f = std::get_if<TaskAssignFrame>(&frame)) assigned.insert(assigned.end(), f->assignments.begin(), f->assignments.end());
			return true;
		};
		deps.is_dedicated_runner = [](const std::string& id) { return id == "org-runner"; };
		deps.now = shared::now_ms;
		deps.new_id = [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++counter); };
		ledger = std::make_unique<TaskLedger>(std::move(deps));

		auto db = files.open();
		projects::ensure_project_codes_schema(db);
		projects = std::make_unique<projects::ProjectCodesRepository>(std::move(db));
		projects->register_project({"Cf", "ConfluX", "/repo/Cf", "LUDIARS/ConfluX", "test"}, 1);
		projects->set_revisor_workflow("Cf", "revisor", 1);
		projects->set_public_issues("Cf", true, 1);
		config = std::make_unique<settings::ConfigTables>(files.open(), box());

		app::BountyRuntimeDeps bounty;
		bounty.open_db = [this] { return files.open(); };
		bounty.enabled = true;
		bounty.projects = projects.get();
		bounty.config = config.get();
		bounty.box = &secret;
		bounty.ledger = ledger.get();
		bounty.observations = &observations;
		bounty.site_owners = {{"site-a", "someone"}};
		bounty.actio.bindings = [](const std::optional<actio::BindingScope>&) {
			actio::Binding binding{"/repo/Cf", "ConfluX", "Cf", "owner", "loopback", std::nullopt, std::nullopt, "team", std::nullopt};
			return std::vector<actio::Binding>{binding};
		};
		bounty.actio.request = [this](const actio::Binding&, const std::string&, const std::string& path, const std::optional<Json>& body) {
			actio_calls.push_back(Json{{"path", path}, {"body", body.value_or(Json(nullptr))}});
			return Json{{"id", "t1"}, {"status", "open"}};
		};
		runtime = std::make_unique<app::BountyRuntime>(std::move(bounty), std::nullopt);
	}
	void see(const std::string& site, const std::vector<std::string>& rows) {
		std::string items;
		for (const auto& row : rows) items += (items.empty() ? "" : ",") + row;
		const auto parsed = nexus::parse_observation_report(R"({"schemaVersion":1,"snapshot":{"snapshotId":"s","complete":true,"observedAt":"2026-12-14T10:00:00.000Z"},"observations":[)" + items + "]}");
		LAPILLI_CHECK(parsed.value.has_value());
		observations.apply(site, *parsed.value, shared::now_ms());
	}
	Json call(const std::string& method, const std::string& path, const Json& body, int status) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = path;
		request.remote_address = "127.0.0.1";
		request.body = lapilli::json::stringify(body);
		http::RequestContext context;
		context.admin_actor = web_sso::AdminActor::Allowed;
		const auto response = http::handle_bounty(runtime->routes(), request, context);
		LAPILLI_CHECK_EQ(response->status, status);
		return lapilli::json::parse(response->body);
	}
	std::string report(const std::string& session, int status = 201) {
		const auto body = call("POST", "/v1/bounty/reports", Json{{"session_id", session}, {"project", "Cf"}, {"what_happened", "落ちる"}}, status);
		return body.contains("report_id") ? body.at("report_id").get<std::string>() : body.at("error").get<std::string>();
	}
	Json row(const std::string& id) { return runtime->routes().bounty->store.report(id).value(); }
	void tick() { runtime->routes().bounty->tick(); }
	//ランナーが精査を通して作業を終える
	void work(const std::string& summary, const std::optional<std::string>& url = std::nullopt) {
		assigned.clear();
		TaskClaimFrame claim{"c", 1, {RunnerKind::OrgDedicated, {"claude"}, {"Cf"}, {TaskContract::OrgKey}, TaskDataClass::Internal}};
		ledger->handle_frame("org-runner", claim);
		LAPILLI_CHECK_EQ(assigned.size(), 1u);
		LAPILLI_CHECK(assigned[0].untrusted_input);
		const auto review = assigned[0].assignment_id;
		assigned.clear();
		ledger->handle_frame("org-runner", TaskVerdictFrame{review, TaskVerdict::Proceed, "未着手"});
		if (assigned.empty()) ledger->handle_frame("org-runner", claim);
		LAPILLI_CHECK_EQ(assigned.size(), 1u);
		ledger->handle_frame("org-runner", TaskResultFrame{assigned[0].assignment_id, TaskOutcome::Done, summary, url, std::nullopt});
	}
};

constexpr const char* kAccepted = R"({"verdict":"accepted","severity":"s2","sensitive":false,"hotfix_eligible":true,"public_title":"落ちる","reason":"確認した"})";

} // namespace

LAPILLI_TEST("動いていると分かる走行だけが報告できる") {
	Setup t;
	t.see("site-a", {observation("run-1", "active"), observation("run-2", "ended")});
	LAPILLI_CHECK_EQ(t.report("run-2", 403), "invalid_session");
	LAPILLI_CHECK_EQ(t.report("none", 403), "invalid_session");
	LAPILLI_CHECK_EQ(t.row(t.report("run-1")).at("reporter_session_id"), "run-1");
}

LAPILLI_TEST("報告を専用ランナーが仕分け、修正の PR が配備されたら閉じて知らせに載せる") {
	Setup t;
	t.see("site-a", {observation("run-1", "active")});
	const auto id = t.report("run-1");
	t.tick();
	t.work(kAccepted);
	t.tick();
	LAPILLI_CHECK_EQ(t.row(id).at("status"), "fixing");
	LAPILLI_CHECK(t.actio_calls.at(0).at("body").at("sourceRef") == id);
	t.work("直しました", "https://revisor.example/pull-requests/42");
	t.tick();
	LAPILLI_CHECK_EQ(t.row(id).at("fix_pr"), "42");
	const auto changes = deploy::parse_revisor_changes(Json{{"pullRequests", Json::array({Json{{"number", 42}}, Json{{"number", 43}}})}, {"notice", "直した"}});
	const deploy::ServiceDeployedEvent event{"conflux", "1111111aaaa", "2222222bbbb", "1.0", "", 0};
	deploy::DeploymentLookup lookup;
	lookup.find_project = [](const std::string&) { return deploy::DeployProject{"LUDIARS/ConfluX", {{"cc-channel", "main"}}, "Cf"}; };
	lookup.changes = [&](const std::string&, const std::string&, const std::string&) { return changes; };
	lookup.resolved_reports = [&](const std::string& project, const deploy::ServiceDeployedEvent& e, const std::vector<std::string>& prs) {
		return t.runtime->resolved_section(project, e.code, e.current_hash, prs);
	};
	std::string posted;
	deploy::DeliveryPorts ports;
	ports.cc_channel = [&](const std::string& content) { posted = content; };
	const deploy::NoticeLedger ledger{[](const std::vector<std::string>& targets) { return std::optional(targets); }, [](const std::string&) {}, {}};
	deploy::handle_service_deployment(event, ledger, lookup, ports);
	LAPILLI_CHECK_EQ(posted, "[conflux] デプロイ反映 1111111→2222222 / 1.0\nmerged PR 2 本\n> 直した\n解決したバグ報告:\n- `" + id + "` 落ちる (報告: AI セッション (依頼者: 匿名))");
	LAPILLI_CHECK_EQ(t.row(id).at("status"), "deployed");
	LAPILLI_CHECK_EQ(t.call("GET", "/v1/projects/public-issues", nullptr, 200).at("projects").size(), 1u);
}

LAPILLI_TEST("hotfix にしない報告は、タスクに取り組む走行の PR を観測から拾う") {
	Setup t;
	t.see("site-a", {observation("run-1", "active")});
	const auto id = t.report("run-1");
	t.call("PUT", "/v1/admin/bounty/cocoiru-key", Json{{"key", "0123456789abcdef"}}, 200);
	t.call("POST", "/v1/admin/bounty/reports/" + id + "/judgement", Json{{"verdict", "accepted"}, {"reason", "採用"}}, 200);
	LAPILLI_CHECK_EQ(t.row(id).at("status"), "fix_pending");
	t.see("site-b", {observation("run-9", "active", Json{{"taskKeys", Json::array({"actio:t1"})}, {"prUrl", "https://revisor.example/pull-requests/7"}})});
	t.tick();
	const auto row = t.row(id);
	LAPILLI_CHECK(row.at("status") == "fix_submitted" && row.at("fix_pr") == "7");
}

LAPILLI_TEST("Cocoiru の鍵は二重に暗号化した TS 版の形で置き、消せる") {
	Setup t;
	LAPILLI_CHECK_EQ(t.call("GET", "/v1/admin/bounty/cocoiru-key", nullptr, 200).at("configured"), false);
	t.call("PUT", "/v1/admin/bounty/cocoiru-key", Json{{"key", " 0123456789abcdef "}}, 200);
	const auto raw = t.files.raw("schema_meta", "bounty.cocoiru_operator_key_enc").value();
	const auto once = t.secret.decrypt(raw).value();
	LAPILLI_CHECK(shared::is_encrypted(once));
	LAPILLI_CHECK_EQ(t.secret.decrypt(once).value(), "0123456789abcdef");
	LAPILLI_CHECK_EQ(t.call("PUT", "/v1/admin/bounty/cocoiru-key", Json{{"key", nullptr}}, 200).at("configured"), false);
	//hotfix の上限は設定の画面の値
	t.config->transaction([](settings::ConfigOps& ops) { ops.set(SettingStore::Meta, "bounty.hotfix_daily_limit", "2"); });
	LAPILLI_CHECK_EQ(t.runtime->routes().hotfix_daily_limit(), 2);
}
