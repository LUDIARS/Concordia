// Domain: nexus-intake
// 各自の Nexus の編集ゲートが読む事実の口 (計画の決定 88)。
//   本物の登録簿・組織・設定・PR の表の上で組み立てを動かし、Revisor だけを偽の一覧に差し替える。
#include "admin/admin_settings.hpp"
#include "app/gate_facts_runtime.hpp"
#include "dictionary/use_cases.hpp"
#include "nexus_inbound_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace {

pr::RepositoryRecord registered(const std::string& repository, const std::optional<std::string>& workflow) {
	return {repository, "E:/work/secret-place", "main", workflow, {}};
}

struct Fixture {
	InboundSites net{1798070400000};
	config::MapEnv env;
	settings::ConfigTables tables{net.files.open(), box()};
	std::unique_ptr<projects::ProjectCodesRepository> codes;
	std::unique_ptr<org::Store> org;
	std::unique_ptr<pr::PrRecordsRepository> prs;
	std::vector<pr::RepositoryRecord> records = {registered("LUDIARS/Concordia", std::nullopt), registered("LUDIARS/Nexus", "github")};
	bool revisor_down = false;
	int listed = 0;
	std::map<std::string, std::string> local_prs = {{"lpr-1", "merged"}, {"lpr-2", "open"}, {"lpr-3", "closed"}, {"lpr-4", "unknown"}};
	std::vector<std::string> logged;
	std::unique_ptr<app::GateFacts> runtime;
	http::RouteDeps deps;

	explicit Fixture(bool org_mode = true) {
		auto db = net.files.open();
		projects::ensure_project_codes_schema(db);
		pr::ensure_pr_schema(db);
		org::ensure_schema(db);
		dictionary::ensure_use_case_schema(db);
		codes = std::make_unique<projects::ProjectCodesRepository>(net.files.open());
		if (org_mode) org = std::make_unique<org::Store>(std::move(db));
		prs = std::make_unique<pr::PrRecordsRepository>(net.files.open());
		app::GateFactsOptions options;
		options.projects = codes.get();
		options.org = org.get();
		options.tables = &tables;
		options.env = &env;
		options.prs = prs.get();
		options.repositories = [this] {
			++listed;
			if (revisor_down) throw std::runtime_error("Revisor が落ちている");
			return records;
		};
		options.local_pr_status = [this](const std::string& id) -> std::optional<std::string> {
			const auto it = local_prs.find(id);
			return it == local_prs.end() ? std::nullopt : std::optional(it->second);
		};
		options.now_ms = [this] { return net.now; };
		runtime = std::make_unique<app::GateFacts>(std::move(options));
		deps.nexus.sites = &net.sites;
		runtime->connect(deps, [this](const std::string& line) { logged.push_back(line); });
	}
	Answer get(const std::string& target) { return answer_of(http::handle_gate_facts(deps.gate_facts, net.signed_request("site-a", "GET", target), {})); }
	Json facts() {
		const auto answer = get("/v1/nexus/gate-facts");
		LAPILLI_CHECK_EQ(answer.status, 200);
		return answer.body;
	}
	std::string state(const std::string& encoded) { return get("/v1/nexus/pr-state?pr=" + encoded).body.value("state", std::string("(無し)")); }
};

//通す・止めるを表す鍵が、どの深さにも無い
bool has_verdict(const Json& value) {
	if (value.is_array()) return std::any_of(value.begin(), value.end(), has_verdict);
	if (!value.is_object()) return false;
	for (const auto& [key, item] : value.items()) {
		for (const char* word : {"allow", "allowed", "deny", "denied", "blocked", "block", "decision", "verdict", "permitted"}) {
			if (key == word) return true;
		}
		if (has_verdict(item)) return true;
	}
	return false;
}

} // namespace

LAPILLI_TEST("ワークフロー: Revisor の登録がそのまま出て、書いていない登録は revisor になる") {
	Fixture f;
	const auto got = f.facts();
	LAPILLI_CHECK_EQ(got.at("schemaVersion"), Json(1));
	const auto& workflows = got.at("workflows");
	LAPILLI_CHECK_EQ(workflows.at("known"), Json(true));
	LAPILLI_CHECK_EQ(workflows.at("asOf"), Json(shared::format_iso_ms(f.net.now)));
	LAPILLI_CHECK_EQ(workflows.at("repositories"),
		(Json::array({Json{{"origin", "ludiars/concordia"}, {"workflow", "revisor"}}, Json{{"origin", "ludiars/nexus"}, {"workflow", "github"}}})));
}

LAPILLI_TEST("ワークフロー: 書き方が違っても同じ remote は 1 つ。2 つ以上の登録は unknown で、場所で登録した物は出さない") {
	Fixture f;
	f.records = {registered("https://github.com/LUDIARS/Actio.git", "github"), registered("ludiars/actio", "revisor"), registered("git@github.com:LUDIARS/Pictor.git", "github"),
		registered("E:/work/secret-place", "revisor")};
	LAPILLI_CHECK_EQ(f.facts().at("workflows").at("repositories"),
		(Json::array({Json{{"origin", "ludiars/actio"}, {"workflow", "unknown"}}, Json{{"origin", "ludiars/pictor"}, {"workflow", "github"}}})));
}

LAPILLI_TEST("ワークフロー: 1 度も読めていなければ known は false。登録が無いこととは区別できる") {
	Fixture f;
	f.revisor_down = true;
	const auto unknown = f.facts().at("workflows");
	LAPILLI_CHECK_EQ(unknown, (Json{{"known", false}, {"asOf", nullptr}, {"repositories", Json::array()}}));
	f.revisor_down = false;
	f.records.clear();
	f.net.now += 5000;
	const auto empty = f.facts().at("workflows");
	LAPILLI_CHECK_EQ(empty.at("known"), Json(true));
	LAPILLI_CHECK_EQ(empty.at("repositories"), Json::array());
}

LAPILLI_TEST("ワークフロー: 読めなくなったら最後に読めた分を、読んだ時刻のまま返す") {
	Fixture f;
	const auto before = f.facts();
	f.revisor_down = true;
	f.net.now += 60000;
	const auto after = f.facts();
	LAPILLI_CHECK_EQ(after.at("workflows"), before.at("workflows"));
	LAPILLI_CHECK_EQ(after.at("revision"), before.at("revision"));
	LAPILLI_CHECK_EQ(f.listed, 2);
}

LAPILLI_TEST("ワークフロー: 続けて聞かれても 5 秒は読み直さず、過ぎたらその場で読み直す") {
	Fixture f;
	f.facts();
	f.records[1].workflow = "revisor";
	f.net.now += 4999;
	LAPILLI_CHECK_EQ(f.facts().at("workflows").at("repositories").at(1).at("workflow"), Json("github"));
	LAPILLI_CHECK_EQ(f.listed, 1);
	f.net.now += 1;
	LAPILLI_CHECK_EQ(f.facts().at("workflows").at("repositories").at(1).at("workflow"), Json("revisor"));
	LAPILLI_CHECK_EQ(f.listed, 2);
}

LAPILLI_TEST("ワークフロー: 同時に聞かれたら読みに行くのは 1 本で、ほかはその結果を受け取る") {
	std::atomic<int> calls = 0;
	std::atomic<bool> release = false;
	nexus::WorkflowRegistry registry({[&] {
		++calls;
		while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return std::vector<nexus::RepositoryWorkflow>{{"LUDIARS/Nexus", "github"}};
	}, [] { return std::int64_t{1000}; }});
	std::atomic<int> answered = 0;
	std::vector<std::thread> askers;
	for (int i = 0; i < 4; ++i) {
		askers.emplace_back([&] {
			const auto copy = registry.read();
			if (copy && copy->repositories.size() == 1) ++answered;
		});
	}
	while (calls == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	release = true;
	for (auto& asker : askers) asker.join();
	LAPILLI_CHECK_EQ(calls.load(), 1);
	LAPILLI_CHECK_EQ(answered.load(), 4);
}

LAPILLI_TEST("プロジェクト: 旗と remote が出る。remote の無い登録と、場所で書いた remote は null") {
	Fixture f;
	f.codes->register_project({"Cc", "Concordia", "E:/work/secret-place/Concordia", "https://github.com/LUDIARS/Concordia.git", "k"}, 1);
	f.codes->register_project({"Lo", "Local", "E:/work/secret-place/Local", std::nullopt, "k"}, 1);
	projects::ProjectCodePatch patch;
	patch.ddd_enabled = patch.tests_required = patch.conflux_flow = true;
	f.codes->update("Cc", patch, 2);
	const auto projects = f.facts().at("projects");
	LAPILLI_CHECK_EQ(projects, (Json::array({
		Json{{"code", "Cc"}, {"project", "Concordia"}, {"origin", "ludiars/concordia"}, {"ddd", true}, {"contract", false}, {"tests", true}, {"ontimeTests", false}, {"confluxFlow", true}},
		Json{{"code", "Lo"}, {"project", "Local"}, {"origin", nullptr}, {"ddd", false}, {"contract", false}, {"tests", false}, {"ontimeTests", false}, {"confluxFlow", false}}})));
}

LAPILLI_TEST("チームと部署: 名前は出さず、設定の決まった語だけ。廃止したユースケースの部署は出ない") {
	Fixture f;
	f.org->write([](org::Tx& tx) {
		tx.exec("INSERT INTO teams(id, name, slug, settings_json, created_at, updated_at) VALUES ('team_a', '秘めたチーム', 'hidden', "
				"'{\"test_policy\":\"custos-unity\",\"worktree\":\"repo-root-only\",\"visibility\":\"private\",\"pr_rules\":{\"base\":\"main\"}}', 1, 1)");
		tx.exec("INSERT INTO teams(id, name, slug, settings_json, created_at, updated_at) VALUES ('team_b', 'b', 'b', '{\"worktree\":\"とても自由\"}', 1, 1)");
		tx.exec("INSERT INTO teams(id, name, slug, settings_json, created_at, updated_at) VALUES ('team_c', 'c', 'c', '{', 1, 1)");
		tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES ('team_a', 'LUDIARS/Pictor'), ('team_a', 'https://github.com/ludiars/pictor'), ('team_a', 'E:/work/secret-place')");
		tx.exec("INSERT INTO use_cases(id, name, slug, format, work_mode, archived_at, created_at, updated_at) VALUES "
				"('uc_ask', '質問', 'ask', 'qa', 'read-only', NULL, 1, 1), ('uc_make', '開発', 'make', 'dev', 'edit', NULL, 1, 1), ('uc_old', '昔', 'old', 'qa', 'read-only', 5, 1, 1)");
		tx.exec("INSERT INTO departments(id, name, slug, use_case_id, created_at, updated_at) VALUES "
				"('d1', '相談', 'd1', 'uc_ask', 1, 1), ('d2', '開発', 'd2', 'uc_make', 1, 1), ('d3', '昔', 'd3', 'uc_old', 1, 1), ('d4', '無し', 'd4', NULL, 1, 1)");
		return 0;
	});
	const auto got = f.facts();
	LAPILLI_CHECK_EQ(got.at("teams"), (Json::array({
		Json{{"id", "team_a"}, {"origins", {"ludiars/pictor"}}, {"testPolicy", "custos-unity"}, {"worktree", "repo-root-only"}, {"visibility", "private"}},
		Json{{"id", "team_b"}, {"origins", Json::array()}, {"testPolicy", nullptr}, {"worktree", nullptr}, {"visibility", nullptr}},
		Json{{"id", "team_c"}, {"origins", Json::array()}, {"testPolicy", nullptr}, {"worktree", nullptr}, {"visibility", nullptr}}})));
	LAPILLI_CHECK_EQ(got.at("departments"), (Json::array({Json{{"id", "d1"}, {"workMode", "read-only"}}, Json{{"id", "d2"}, {"workMode", "edit"}}})));
	LAPILLI_CHECK(lapilli::json::stringify(got).find("秘めた") == std::string::npos);
}

LAPILLI_TEST("個人モード: チームと部署は空で、ほかの事実は出る") {
	Fixture f(false);
	const auto got = f.facts();
	LAPILLI_CHECK_EQ(got.at("teams"), Json::array());
	LAPILLI_CHECK_EQ(got.at("departments"), Json::array());
	LAPILLI_CHECK_EQ(got.at("workflows").at("repositories").size(), std::size_t{2});
}

LAPILLI_TEST("設定: 強いモデルは既定か保存した名前。許可リストは名前だけが出て、場所は数だけになる") {
	Fixture f;
	const auto initial = f.facts();
	LAPILLI_CHECK_EQ(initial.at("strongImplModels"), (Json{"fable", "sol-ultra"}));
	LAPILLI_CHECK_EQ(initial.at("mainPushAllowlist"), Json::array());
	LAPILLI_CHECK_EQ(initial.at("mainPushAllowlistPaths"), Json(0));
	f.tables.transaction([](settings::ConfigOps& ops) {
		admin::set_strong_impl_models(ops, {"big-model"});
		ops.set(settings::SettingStore::Meta, "harness.main_push_allowlist", R"(["melpot","E:/work/secret-place/Tool","/home/secret-place/tool"])");
	});
	const auto got = f.facts();
	LAPILLI_CHECK_EQ(got.at("strongImplModels"), (Json::array({"big-model"})));
	LAPILLI_CHECK_EQ(got.at("mainPushAllowlist"), (Json::array({"melpot"})));
	LAPILLI_CHECK_EQ(got.at("mainPushAllowlistPaths"), Json(2));
	LAPILLI_CHECK(got.at("revision") != initial.at("revision"));
}

LAPILLI_TEST("事実だけ: 通す・止めるを表す欄も、フォルダの場所も、どこにも出ない") {
	Fixture f;
	f.codes->register_project({"Cc", "Concordia", "E:/work/secret-place/Concordia", "LUDIARS/Concordia", "k"}, 1);
	f.records.push_back(registered("E:/work/secret-place", "revisor"));
	const auto got = f.facts();
	LAPILLI_CHECK(!has_verdict(got));
	LAPILLI_CHECK(lapilli::json::stringify(got).find("secret-place") == std::string::npos);
	const auto pr = f.get("/v1/nexus/pr-state?pr=lpr-1");
	LAPILLI_CHECK(!has_verdict(pr.body));
	LAPILLI_CHECK_EQ(pr.body, (Json{{"schemaVersion", 1}, {"pr", "lpr-1"}, {"state", "merged"}}));
}

LAPILLI_TEST("revision: 時刻だけが進んでも同じで、旗が変わると変わる") {
	Fixture f;
	f.codes->register_project({"Cc", "Concordia", "E:/a", "LUDIARS/Concordia", "k"}, 1);
	const auto first = f.facts();
	f.net.now += 10000;
	const auto later = f.facts();
	LAPILLI_CHECK(first.at("workflows").at("asOf") != later.at("workflows").at("asOf"));
	LAPILLI_CHECK_EQ(first.at("revision"), later.at("revision"));
	projects::ProjectCodePatch patch;
	patch.contract_enabled = true;
	f.codes->update("Cc", patch, 2);
	LAPILLI_CHECK(f.facts().at("revision") != first.at("revision"));
}

LAPILLI_TEST("PR の状態: Revisor の ID・GitHub の URL・owner/repo#番号。確かめられなければ unknown") {
	Fixture f;
	pr::UpsertInput input;
	input.repo_origin = "LUDIARS/Nexus";
	input.number = 7;
	f.prs->upsert_from_stat(input);
	LAPILLI_CHECK_EQ(f.state("lpr-1"), std::string("merged"));
	LAPILLI_CHECK_EQ(f.state("lpr-2"), std::string("unmerged"));
	LAPILLI_CHECK_EQ(f.state("lpr-3"), std::string("unmerged"));	//取り下げは「入った」ではない
	LAPILLI_CHECK_EQ(f.state("lpr-4"), std::string("unknown"));
	LAPILLI_CHECK_EQ(f.state("lpr-9"), std::string("unknown"));
	LAPILLI_CHECK_EQ(f.state("LUDIARS%2FNexus%237"), std::string("unmerged"));
	LAPILLI_CHECK_EQ(f.state("https%3A%2F%2Fgithub.com%2FLUDIARS%2FNexus%2Fpull%2F7"), std::string("unmerged"));
	LAPILLI_CHECK_EQ(f.state("LUDIARS%2FNexus%238"), std::string("unknown"));
	pr::ReconcileInput merged;
	merged.repo_origin = "LUDIARS/Nexus";
	merged.number = 7;
	merged.state = "merged";
	f.prs->reconcile(merged);
	LAPILLI_CHECK_EQ(f.state("LUDIARS%2FNexus%237"), std::string("merged"));
}

LAPILLI_TEST("PR の指し方: 読めない物は 400") {
	Fixture f;
	for (const char* query : {"", "?pr=", "?pr=a%20b", "?pr=a%0Ab", "?pr=https%3A%2F%2Fgithub.com%2FLUDIARS%2FNexus", "?pr=https%3A%2F%2Fgithub.com%2FLUDIARS%2FNexus%2Fpull%2F7x"}) {
		const auto answer = f.get(std::string("/v1/nexus/pr-state") + query);
		LAPILLI_CHECK_EQ(answer.status, 400);
		LAPILLI_CHECK_EQ(answer.error(), std::string("invalid_pr"));
	}
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/pr-state?pr=" + std::string(301, 'a')).status, 400);
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/pr-state?pr=" + std::string(300, 'a')).status, 200);
}

LAPILLI_TEST("名乗り: 拠点のトークンが要り、公開側と知らない接続元からは読めない。書く要求は 405") {
	Fixture f;
	const auto call = [&](const lapilli::http::ServerRequest& request, const http::RequestContext& context = {}) { return answer_of(http::handle_gate_facts(f.deps.gate_facts, request, context)); };
	for (const char* path : {"/v1/nexus/gate-facts", "/v1/nexus/pr-state?pr=lpr-1"}) {
		LAPILLI_CHECK_EQ(call(InboundSites::request("GET", path)).status, 401);
		LAPILLI_CHECK_EQ(call(InboundSites::request("GET", path), InboundSites::admin()).status, 401);
		http::RequestContext outside;
		outside.public_side = true;
		LAPILLI_CHECK_EQ(call(f.net.signed_request("site-a", "GET", path), outside).status, 403);
		auto far = f.net.signed_request("site-a", "GET", path);
		far.remote_address = "203.0.113.9";
		LAPILLI_CHECK_EQ(call(far).status, 403);
		LAPILLI_CHECK_EQ(call(f.net.signed_request("site-a", "POST", path, "{}")).status, 405);
	}
	LAPILLI_CHECK(!http::handle_gate_facts(f.deps.gate_facts, InboundSites::request("GET", "/v1/nexus/gate-facts/x"), {}));
	f.deps.gate_facts.sites = nullptr;
	LAPILLI_CHECK_EQ(call(f.net.signed_request("site-a", "GET", "/v1/nexus/gate-facts")).error(), std::string("nexus_unavailable"));
}

LAPILLI_TEST("読めないとき: 登録簿が無ければ 503、途中で失敗したら 500 で、欠けた事実を返さない") {
	Fixture f;
	const auto full = f.deps.gate_facts.facts;
	f.deps.gate_facts.facts = nullptr;
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/gate-facts").error(), std::string("gate_facts_unavailable"));
	f.deps.gate_facts.facts = []() -> nexus::GateFactSources { throw std::runtime_error("E:/work/secret-place"); };
	const auto broken = f.get("/v1/nexus/gate-facts");
	LAPILLI_CHECK_EQ(broken.status, 500);
	LAPILLI_CHECK_EQ(broken.body, (Json{{"error", "gate_facts_unreadable"}}));
	LAPILLI_CHECK_EQ(f.logged.size(), std::size_t{1});
	LAPILLI_CHECK(f.logged.at(0).find("secret-place") == std::string::npos);
	f.deps.gate_facts.facts = full;
	LAPILLI_CHECK_EQ(f.get("/v1/nexus/gate-facts").status, 200);
}
