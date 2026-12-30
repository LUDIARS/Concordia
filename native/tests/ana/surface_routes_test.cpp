// Domain: ana-engine
// 運営の HTTP: 本人の決め方と権限の表、書込の守り、読む口の中身。要求の構造体を直接渡す。
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"
#include "web/screen_bar.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

enum class Who { local, token, sso_owner, sso_reviewer, sso_stranger, tunnel };

http::RequestContext context_of(Who who) {
	http::RequestContext out;
	if (who == Who::token) out.admin_actor = web_sso::AdminActor::Allowed;
	if (who == Who::local || who == Who::token) return out;
	out.public_side = true;
	if (who == Who::tunnel) return out;
	web_sso::EnterpriseSession session;
	session.user_id = who == Who::sso_owner ? "owner-1" : who == Who::sso_reviewer ? "reviewer-1" : "stranger-1";
	session.organization_role = "owner";
	out.web_identity = session;
	return out;
}

config::ModeDecision solo() { return {config::Mode::solo, "owner-1"}; }
config::ModeDecision org_mode() { return {config::Mode::org, std::nullopt}; }

ServerRequest get(const std::string& target) {
	ServerRequest out;
	out.method = "GET";
	out.target = target;
	const auto mark = target.find('?');
	out.path = target.substr(0, mark);
	if (mark != std::string::npos) out.query = target.substr(mark + 1);
	return out;
}
//同じオリジンの画面からの送信
ServerRequest post(const std::string& path, const Json& body = Json::object()) {
	auto out = get(path);
	out.method = "POST";
	out.body = body.dump();
	out.headers = {{"host", "cc.test"}, {"origin", "https://cc.test"}, {"sec-fetch-site", "same-origin"}, {"content-type", "application/json; charset=utf-8"}};
	return out;
}

struct Http {
	SurfaceBench bench{[](surface::Config& config, surface::RuntimeDeps&) { config.public_host = true; }};
	config::ModeDecision mode = solo();

	ServerResponse send(const ServerRequest& request, Who who = Who::token) const { return surface::handle(*bench.runtime, mode, request, context_of(who)); }
	Json read(const std::string& target, Who who = Who::token) const {
		const auto response = send(get(target), who);
		LAPILLI_CHECK_EQ(response.status, 200);
		return lapilli::json::parse(response.body);
	}
	//断りの機械名。通ったら空
	std::string refusal(const ServerRequest& request, int status, Who who = Who::token) const {
		const auto response = send(request, who);
		if (response.status != status) throw lapilli::test::Failure("status " + std::to_string(response.status) + ": " + response.body);
		const auto body = lapilli::json::parse(response.body);
		if (status == 200) return {};
		LAPILLI_CHECK(!body.at("message").get<std::string>().empty());
		return body.at("error").get<std::string>();
	}
	static Json start_body(const std::string& key = "s1") {
		return {{"project", "p1"}, {"flow", "release-check"}, {"startKey", key}, {"entity", "b7"}, {"title", "b7 の公開"}, {"inputs", {{"build", "b7"}}}};
	}
	Json answer_body(const char* choice) { return {{"rev", bench.decision().rev}, {"choice", choice}}; }
	std::string decision_path() { return "/v1/ana/decisions/" + bench.decision().id; }
};

const std::vector<std::string> kReads{"/v1/ana/runs", "/v1/ana/decisions", "/v1/ana/services", "/v1/ana/flows", "/v1/ana/metrics", "/ana", "/ana/workflows"};

} // namespace

LAPILLI_TEST("only its own paths are taken") {
	for (const char* path : {"/ana", "/ana/", "/ana/x", "/v1/ana", "/v1/ana/runs"}) LAPILLI_CHECK(surface::owns(path));
	for (const char* path : {"/", "/analysis", "/v1/analytics", "/v1", "/v1/anatomia/x"}) LAPILLI_CHECK(!surface::owns(path));
}

LAPILLI_TEST("who the person is") {
	const auto check = [](const config::ModeDecision& mode, Who who, const std::string& id, bool verified) {
		const auto person = surface::person_of(mode, context_of(who));
		return person.id == id && person.verified == verified;
	};
	LAPILLI_CHECK(check(solo(), Who::token, "owner-1", true));
	LAPILLI_CHECK(check(org_mode(), Who::token, "", false));	//組織では、管理トークンは誰の証明にもならない
	LAPILLI_CHECK(check(solo(), Who::local, "", false));
	LAPILLI_CHECK(check(org_mode(), Who::local, "", false));
	LAPILLI_CHECK(check(org_mode(), Who::sso_reviewer, "reviewer-1", true));
	auto both = context_of(Who::sso_reviewer);
	both.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK_EQ(surface::person_of(solo(), both).id, std::string("reviewer-1"));	//SSO の人を、トークンで持ち主に読み替えない
}

LAPILLI_TEST("the public side sees nothing by default") {
	Http h;
	SurfaceBench closed;
	const std::string plain = R"({"error":"not_found"})";
	for (const auto& path : kReads) {
		for (const auto who : {Who::tunnel, Who::sso_owner}) {
			const auto response = surface::handle(*closed.runtime, solo(), get(path), context_of(who));
			LAPILLI_CHECK_EQ(response.status, 404);
			LAPILLI_CHECK_EQ(response.body, plain);
		}
		LAPILLI_CHECK_EQ(h.send(get(path), Who::tunnel).status, 404);	//開いていても、本人と分からない公開側には出さない
		LAPILLI_CHECK_EQ(h.send(get(path), Who::sso_owner).status, 200);
		LAPILLI_CHECK_EQ(h.send(get(path), Who::local).status, 200);
	}
	LAPILLI_CHECK_EQ(surface::handle(*closed.runtime, solo(), post("/v1/ana/runs", Http::start_body()), context_of(Who::sso_owner)).status, 404);
}

LAPILLI_TEST("starting a run by role") {
	Http h;
	const auto start = post("/v1/ana/runs", Http::start_body());
	LAPILLI_CHECK_EQ(h.refusal(start, 403, Who::local), std::string("identity_required"));
	LAPILLI_CHECK_EQ(h.refusal(start, 403, Who::sso_stranger), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refusal(start, 403, Who::sso_reviewer), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.read("/v1/ana/runs")["runs"].size(), std::size_t{0});
	LAPILLI_CHECK_EQ(h.refusal(start, 200, Who::sso_owner), std::string());
	const auto again = lapilli::json::parse(h.send(start).body);	//ソロの持ち主は、SSO でもトークンでも同じ人
	LAPILLI_CHECK(again["existing"] == true);
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/runs", Http::start_body("s2")), 409), std::string("busy"));
	h.mode = org_mode();
	LAPILLI_CHECK_EQ(h.refusal(start, 403, Who::token), std::string("identity_required"));
}

LAPILLI_TEST("answering a decision by role") {
	Http h;
	h.bench.start("release-check");
	LAPILLI_CHECK(h.read("/v1/ana/decisions")["decisions"][0]["request"] == Json::array({{{"name", "build"}, {"value", "b7"}}}));
	const auto run_url = "/v1/ana/runs/" + h.read("/v1/ana/runs")["runs"][0]["id"].get<std::string>();
	const auto pending = h.read(run_url);
	LAPILLI_CHECK(pending["run"]["status"] == "waiting_person");
	LAPILLI_CHECK(h.read(run_url)["history"] == pending["history"]);
	const auto path = h.decision_path();
	const auto allow = post(path, h.answer_body("allow"));
	LAPILLI_CHECK_EQ(h.refusal(allow, 403, Who::local), std::string("identity_required"));
	LAPILLI_CHECK_EQ(h.refusal(allow, 403, Who::sso_stranger), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refusal(post(path, {{"rev", 9}, {"choice", "allow"}}), 409), std::string("superseded"));
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/decisions/dec-none", h.answer_body("allow")), 404), std::string("not_found"));
	LAPILLI_CHECK_EQ(h.refusal(post(path, h.answer_body("hold")), 200, Who::sso_reviewer), std::string());
	LAPILLI_CHECK_EQ(h.refusal(allow, 200, Who::sso_reviewer), std::string());
	LAPILLI_CHECK_EQ(h.refusal(allow, 200, Who::sso_reviewer), std::string());	//同じ回答の送り直し
	LAPILLI_CHECK_EQ(h.refusal(allow, 409, Who::sso_owner), std::string("conflict"));
	LAPILLI_CHECK(h.read("/v1/ana/runs")["runs"][0]["status"] == "completed");
	const auto completed = h.read(run_url);
	LAPILLI_CHECK(completed["run"]["status"] == "completed");
	LAPILLI_CHECK(completed["run"]["flowRev"] == pending["run"]["flowRev"]);
	LAPILLI_CHECK(completed["history"].size() > pending["history"].size());
}

LAPILLI_TEST("a late answer is refused") {
	Http h;
	h.bench.start("release-check");
	const auto allow = post(h.decision_path(), h.answer_body("allow"));
	h.bench.clock += 86400000;
	LAPILLI_CHECK_EQ(h.refusal(allow, 409), std::string("expired"));
	LAPILLI_CHECK(h.read("/v1/ana/runs")["runs"][0]["status"] == "timed_out");
}

LAPILLI_TEST("operating a run by role") {
	Http h;
	const auto id = h.bench.start("ship").id;
	const auto path = "/v1/ana/runs/" + id + "/";
	for (const char* action : {"cancel", "pause", "resume", "recheck", "reauthenticate"}) {
		LAPILLI_CHECK_EQ(h.refusal(post(path + action), 403, Who::local), std::string("identity_required"));
		LAPILLI_CHECK_EQ(h.refusal(post(path + action), 403, Who::sso_stranger), std::string("forbidden"));
		LAPILLI_CHECK_EQ(h.refusal(post(path + action), 403, Who::sso_reviewer), std::string("forbidden"));
		LAPILLI_CHECK_EQ(h.refusal(post(std::string("/v1/ana/runs/run-none/") + action), 404), std::string("run_not_found"));
		LAPILLI_CHECK_EQ(h.refusal(get(path + action), 405), std::string("method_not_allowed"));	//状態を変える GET は無い
	}
	LAPILLI_CHECK_EQ(h.refusal(post(path + "resume"), 409), std::string("not_possible_now"));
	LAPILLI_CHECK_EQ(h.refusal(post(path + "reauthenticate"), 409), std::string("not_possible_now"));
	LAPILLI_CHECK_EQ(h.refusal(post(path + "pause"), 200), std::string());
	LAPILLI_CHECK_EQ(h.read("/v1/ana/decisions")["decisions"].size(), std::size_t{0});	//止めている間は答えを求めない
	LAPILLI_CHECK_EQ(h.refusal(post(path + "resume"), 200), std::string());
	LAPILLI_CHECK_EQ(h.refusal(post(path + "cancel", {{"reason", "no-longer-needed"}}), 200), std::string());
	LAPILLI_CHECK(h.bench.run(id).status == RunStatus::cancelled);
	LAPILLI_CHECK_EQ(h.refusal(post(path + "cancel"), 409), std::string("not_possible_now"));
}

LAPILLI_TEST("transfer receipts and new task revisions by role") {
	Http h;
	const auto run = h.bench.start("ship");
	LAPILLI_CHECK(h.bench.answer(DecisionChoice::allow) == AnswerOutcome::allowed);
	//証跡が揃うまでは、終わりの工程の文も「完了」も出さない
	const auto waiting = h.read("/v1/ana/runs/" + run.id);
	LAPILLI_CHECK(waiting["run"]["status"] == "blocked" && !waiting["run"].contains("finishedAt"));
	LAPILLI_CHECK(!waiting["run"].dump().contains("公開された") && !waiting["steps"].dump().contains("公開された"));
	const auto path = "/v1/ana/works/" + run.work + "/";
	Json receipt = {{"receiptId", "receipt-1"}, {"workId", run.work}, {"changeId", "change-1"}, {"artifactHash", std::string(64, 'a')}, {"routeId", "route-1"}, {"receiverId", "receiver-1"},
		{"repoId", "repo-demo"}, {"localRef", "refs/heads/topic"}, {"cloudHeadSha", kBuildCommit}, {"localHeadSha", kBuildCommit}, {"clean", true},
		{"receivedAt", "2026-12-24T00:00:00.000Z"}};
	for (const char* action : {"transfer-receipt", "rebase"}) {
		LAPILLI_CHECK_EQ(h.refusal(post(path + action, receipt), 403, Who::local), std::string("identity_required"));
	}
	LAPILLI_CHECK_EQ(h.refusal(post(path + "transfer-receipt", receipt), 403, Who::sso_reviewer), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refusal(post(path + "rebase"), 403, Who::sso_stranger), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/works/work-none/rebase"), 404), std::string("work_not_found"));
	LAPILLI_CHECK_EQ(h.refusal(post(path + "rebase"), 409), std::string("no_task"));
	const auto before = h.read("/v1/ana/runs/" + run.id)["publication"];
	LAPILLI_CHECK(before["gaps"][0]["code"] == "transfer-receipt-missing");
	auto other = receipt;
	other["workId"] = "work-other";
	LAPILLI_CHECK_EQ(h.refusal(post(path + "transfer-receipt", other), 422), std::string("wrong_work"));
	other = receipt;
	other["note"] = "x";
	LAPILLI_CHECK_EQ(h.refusal(post(path + "transfer-receipt", other), 422), std::string("invalid_input"));
	LAPILLI_CHECK_EQ(h.refusal(post(path + "transfer-receipt", receipt), 200), std::string());
	const auto after = h.read("/v1/ana/runs/" + run.id)["publication"];
	LAPILLI_CHECK(after["record"]["transfer"]["receiptId"] == "receipt-1");
	LAPILLI_CHECK(after["gaps"][0]["code"] != "transfer-receipt-missing");
}

LAPILLI_TEST("a task fixes its conditions and asks again when they change") {
	Http h;
	auto body = Http::start_body();
	body.erase("title");
	body["taskId"] = "task-9";
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/runs", body), 404), std::string("task_not_found"));
	h.bench.basis_reads = 0;
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/runs", body), 403, Who::sso_reviewer), std::string("forbidden"));
	LAPILLI_CHECK_EQ(h.bench.basis_reads, 0);
	body["taskId"] = "task-1";
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/runs", body), 422), std::string("needs_mapping"));
	body["criteria"] = {{"c-1", "confirmed"}};
	const auto started = lapilli::json::parse(h.send(post("/v1/ana/runs", body)).body);
	LAPILLI_CHECK(started["run"]["title"] == "公開の前の確かめ");
	const auto stale = post(h.decision_path(), h.answer_body("allow"));
	h.bench.task_revision = "rev-2";
	const auto rebased = lapilli::json::parse(h.send(post("/v1/ana/works/" + started["run"]["work"].get<std::string>() + "/rebase")).body);
	LAPILLI_CHECK(rebased["changed"] == true);
	LAPILLI_CHECK_EQ(h.refusal(stale, 409), std::string("superseded"));
	LAPILLI_CHECK_EQ(h.bench.decision().rev, std::int64_t{2});
}

LAPILLI_TEST("writes from other sites are refused") {
	Http h;
	const auto with = [](const char* name, std::optional<std::string> value) {
		auto out = post("/v1/ana/runs", Http::start_body());
		std::erase_if(out.headers, [name](const auto& header) { return header.first == name; });
		if (value) out.headers.emplace_back(name, *value);
		return out;
	};
	for (const auto who : {Who::token, Who::sso_owner}) {
		LAPILLI_CHECK_EQ(h.refusal(with("sec-fetch-site", "cross-site"), 403, who), std::string("cross_origin"));
		LAPILLI_CHECK_EQ(h.refusal(with("sec-fetch-site", "same-site"), 403, who), std::string("cross_origin"));
		LAPILLI_CHECK_EQ(h.refusal(with("content-type", "text/plain"), 415, who), std::string("json_required"));
		LAPILLI_CHECK_EQ(h.refusal(with("content-type", std::nullopt), 415, who), std::string("json_required"));
	}
	//Cookie だけで動く人は、同じオリジンの証拠が無ければ断る。トークンは画面以外からも使える
	LAPILLI_CHECK_EQ(h.refusal(with("sec-fetch-site", std::nullopt), 403, Who::sso_owner), std::string("cross_origin"));
	LAPILLI_CHECK_EQ(h.refusal(with("origin", "https://evil.test"), 403, Who::sso_owner), std::string("cross_origin"));
	LAPILLI_CHECK_EQ(h.read("/v1/ana/runs")["runs"].size(), std::size_t{0});
	LAPILLI_CHECK_EQ(h.refusal(with("sec-fetch-site", std::nullopt), 200, Who::token), std::string());
}

LAPILLI_TEST("inputs are bounded and closed") {
	Http h;
	const auto start = [&h](const char* key, Json value, int status) {
		auto body = Http::start_body();
		body[key] = std::move(value);
		return h.refusal(post("/v1/ana/runs", body), status);
	};
	LAPILLI_CHECK_EQ(start("extra", 1, 422), std::string("invalid_input"));
	LAPILLI_CHECK_EQ(start("startKey", "a b", 422), std::string("invalid_input"));
	LAPILLI_CHECK_EQ(start("inputs", {{"build", "b7"}, {"more", 1}}, 422), std::string("invalid"));
	LAPILLI_CHECK_EQ(start("title", std::string(600, 'x'), 422), std::string("invalid_input"));
	LAPILLI_CHECK_EQ(start("publicationTargetId", "nowhere", 422), std::string("unknown_target"));
	LAPILLI_CHECK_EQ(start("flow", "no-such-flow", 404), std::string("unknown_flow"));
	LAPILLI_CHECK_EQ(start("title", std::string(70000, 'x'), 413), std::string("too_large"));
	auto broken = post("/v1/ana/runs");
	broken.body = "[1";
	LAPILLI_CHECK_EQ(h.refusal(broken, 400), std::string("invalid_json"));
	const auto id = h.bench.start("release-check").id;
	LAPILLI_CHECK_EQ(h.refusal(post("/v1/ana/runs/" + id + "/pause", {{"reason", "x"}}), 422), std::string("invalid_input"));
	LAPILLI_CHECK_EQ(h.refusal(post(h.decision_path(), {{"rev", 1}, {"choice", "maybe"}}), 422), std::string("invalid_input"));
	for (const char* target : {"/v1/ana/runs?limit=0", "/v1/ana/runs?limit=1000", "/v1/ana/runs?limit=ten", "/v1/ana/metrics?sinceHours=-1", "/v1/ana/flows?project=a%20b"}) {
		LAPILLI_CHECK_EQ(h.refusal(get(target), 422), std::string("invalid_input"));
	}
	for (const char* target : {"/v1/ana", "/v1/ana/nothing", "/ana/x", "/v1/ana/runs/a/b/c"}) LAPILLI_CHECK_EQ(h.refusal(get(target), 404), std::string("not_found"));
	auto removal = post("/v1/ana/runs/" + id);
	removal.method = "DELETE";
	LAPILLI_CHECK_EQ(h.refusal(removal, 405), std::string("method_not_allowed"));
}

LAPILLI_TEST("decisions say what an answer does and who may give it") {
	Http h;
	h.bench.start("record-build");
	const auto view = h.read("/v1/ana/decisions", Who::sso_reviewer);
	const auto& row = view["decisions"][0];
	LAPILLI_CHECK(row["canAnswer"] == true && view["viewer"]["verified"] == true);
	LAPILLI_CHECK(row["then"]["writes"] == true);
	LAPILLI_CHECK(row["then"]["allow"].get<std::string>().contains("1 回だけ"));
	LAPILLI_CHECK(row["then"]["deny"].get<std::string>().contains("取消で終わります"));
	LAPILLI_CHECK(row["request"].dump().contains(kBuildCommit));	//答える人は、対象をここで確かめる
	LAPILLI_CHECK(h.read("/v1/ana/decisions", Who::local)["decisions"][0]["canAnswer"] == false);
	LAPILLI_CHECK(h.read("/v1/ana/decisions", Who::sso_stranger)["decisions"][0]["canAnswer"] == false);
}

LAPILLI_TEST("a run shows its course") {
	Http h;
	h.bench.provider->deliveries = {SyntheticProvider::Delivery::reply_lost};
	auto flow = fixture("flow-record-build");
	flow["flow"] = "read-back";
	flow["initial"] = "verify";
	auto& states = flow["states"].get_ref<Json::array_t&>();
	std::erase_if(states, [](const Json& s) { return s["id"].get<std::string>().starts_with("register"); });
	flow["criteria"].erase(0);
	h.bench.runtime->engine().add_flow(parse_flow(flow).value());
	auto request = h.bench.request("record-build");
	request.flow = "read-back";
	const auto id = h.bench.runtime->engine().start(request).value().run.id;
	h.bench.runtime->tick();
	LAPILLI_CHECK(h.read("/v1/ana/runs")["runs"][0]["unsure"] == true);	//応答が消えた間は「不明」。失敗とは出さない
	h.bench.clock += 2000;
	h.bench.runtime->tick();
	const auto view = h.read("/v1/ana/runs/" + id);
	LAPILLI_CHECK(view["run"]["status"] == "completed" && view["run"]["statusText"] == "完了");
	LAPILLI_CHECK(view["steps"].size() == 2 && view["steps"][1]["current"] == true);
	LAPILLI_CHECK(view["kicks"].size() == 1 && view["kicks"][0]["text"] == "成功");
	LAPILLI_CHECK(view["trace"][0]["operation"] == "Execute" && view["trace"][0]["observed"] == false);
	LAPILLI_CHECK_EQ(view["trace"].size(), std::size_t{3});	//依頼・状態の照会・結果の照会
	LAPILLI_CHECK(view["history"][0]["text"] == "始めた");
	LAPILLI_CHECK(!view.contains("cancel") && !view.contains("publication"));
	LAPILLI_CHECK_EQ(h.refusal(get("/v1/ana/runs/run-none"), 404), std::string("run_not_found"));
}

LAPILLI_TEST("flows and services say why they cannot be used") {
	Http h;
	const auto flows = h.read("/v1/ana/flows")["flows"];
	LAPILLI_CHECK_EQ(flows.size(), std::size_t{3});
	for (const auto& flow : flows) {
		for (const auto& check : flow["projects"]) {
			const bool ready = check["project"] == "p1" || flow["flow"] != "record-build";
			LAPILLI_CHECK(check["startable"] == ready);
			LAPILLI_CHECK(check["problems"].empty() == ready);
		}
	}
	const auto service = h.read("/v1/ana/services")["services"][0];
	LAPILLI_CHECK(service["service"] == "conflux" && service["ready"] == true && service["actions"].size() == 2);
	h.bench.provider->online = false;
	const auto metrics = h.read("/v1/ana/metrics?sinceHours=1");
	LAPILLI_CHECK(metrics["sinceHours"] == 1 && metrics["unmeasured"].size() == 2);
}

LAPILLI_TEST("the page carries a fresh nonce and no outside resources") {
	Http h;
	const auto response = h.send(get("/ana"));
	const auto policy = lapilli::http::header_value(response.headers, "content-security-policy").value();
	const auto from = policy.find("'nonce-") + 7;
	const auto nonce = policy.substr(from, policy.find('\'', from) - from);
	LAPILLI_CHECK(response.body.contains("<script nonce=\"" + nonce + "\">"));
	LAPILLI_CHECK(!policy.contains("unsafe"));
	LAPILLI_CHECK(!response.body.contains("innerHTML") && !response.body.contains("http://") && !response.body.contains("https://"));
	LAPILLI_CHECK(!h.send(get("/ana")).body.contains(nonce));
	LAPILLI_CHECK_EQ(h.refusal(post("/ana"), 405), std::string("method_not_allowed"));
}

LAPILLI_TEST("workflow drafts stay separate from registered flows and live runs") {
	Http h;
	LAPILLI_CHECK(h.send(get("/ana")).body.contains("href=\"/ana/workflows\""));
	const auto response = h.send(get("/ana/workflows"));
	LAPILLI_CHECK_EQ(response.status, 200);
	//上の帯: いまの画面に印を付け、開けない /loops は隠す
	LAPILLI_CHECK(response.body.contains("href=\"/ana/workflows\" aria-current=\"page\""));
	LAPILLI_CHECK(response.body.contains("href=\"/loops\" hidden"));
	LAPILLI_CHECK(concordia::web::screen_bar(concordia::web::Screen::operations, {true, true}).contains("href=\"/loops\">"));
	const auto policy = lapilli::http::header_value(response.headers, "content-security-policy").value();
	LAPILLI_CHECK(policy.contains("connect-src 'none'"));
	LAPILLI_CHECK(!response.body.contains("concordia-admin-token"));
	LAPILLI_CHECK(!response.body.contains("fetch("));
	LAPILLI_CHECK_EQ(h.refusal(post("/ana/workflows"), 405), std::string("method_not_allowed"));
}
