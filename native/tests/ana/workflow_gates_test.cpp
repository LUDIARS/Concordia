// Domain: ana-engine
// 実装の候補の必須検査: 通知の番号・今の候補・過去の判定が、起動し直しても残ること。相手は全部合成。
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"

#include <lapilli/crypto.hpp>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;
using workflows::GateAttempt;

namespace {

const Person kOwner{"owner-1", true};
const Json kFacts = {{"size", "light"}, {"observation", "observed"}};

//人が証跡を確かめるだけの、合成のワークフロー
Json definition(const std::string& summary = "証跡を確かめる") {
	Json inputs;
	for (const auto& [name, type] : std::initializer_list<std::pair<const char*, const char*>>{{"repo", "id"}, {"head", "commit"}, {"base", "commit"}, {"manifest", "hash"}, {"budget", "positive"}, {"size", "id"}, {"observation", "id"}}) {
		inputs[name] = {{"type", type}, {"required", true}};
	}
	return {{"inputs", inputs}, {"initial", "judge"},
		{"states", Json::array({{{"id", "judge"}, {"summary", summary}, {"decision", {{"role", "reviewer"}, {"command", "証跡を受け取る"}, {"reason", "人が確かめる"}, {"expiresMs", 86400000}}}, {"result", {{"approved", "done"}, {"denied", "stopped"}, {"expired", "stopped"}}}},
			{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}})},
		{"criteria", Json::array()}};
}
workflows::GateRule rule() { return {"p1", fixture("gates/implementation"), definition()}; }

Json event(std::int64_t sequence, char head = 'a', char after = '2', const std::string& phase = "implementation.finished") {
	const Json change = {{"id", "unit"}, {"before", std::string(64, '1')}, {"after", std::string(64, after)}};
	const auto digest = lapilli::crypto::sha256_hex(Json::array({1, Json::array({Json::array({"unit", change.at("before"), change.at("after")})})}).dump());
	return {{"schema", 1}, {"issuer", "codex"}, {"artifact", "implementation"}, {"event", phase}, {"repo", "sample"}, {"candidate", "bundle"}, {"sequence", sequence},
		{"head", std::string(40, head)}, {"base", std::string(40, 'f')}, {"manifest", {{"version", 1}, {"changes", Json::array({change})}, {"digest", digest}}}};
}
Json report(const GateAttempt& attempt, const std::string& second = "passed") {
	Json tests = Json::array();
	Json proofs = Json::object();
	for (const auto& check : attempt.policy.at("checks")) {
		const auto name = check.at("id").get<std::string>();
		const auto state = tests.empty() ? std::string("passed") : second;
		const bool failed = state == "failed";
		tests.push_back({{"name", name}, {"state", state}, {"progress", state == "passed" ? 100 : 50}, {"reason", failed ? "mismatch" : ""}, {"evidence", "proof-" + name}});
		proofs["proof-" + name] = {{"pin", attempt.pin}, {"check", check}, {"readable", true}, {"state", state}, {"digest", std::string(64, 'e')}};
	}
	return {{"pin", attempt.pin}, {"proofs", proofs}, {"result", {{"review", "r-1"}, {"head", attempt.fixed.at("head")}, {"score", 80}, {"scale", "0-100"}, {"method", "synthetic"}, {"tests", tests}}}};
}
template <class T>
std::string code(const workflows::Booked<T>& result) { return result ? std::string() : result.error().code; }

struct GateBench {
	TempDir dir;
	std::vector<workflows::GateRule> rules{rule()};
	std::unique_ptr<surface::Runtime> runtime;
	std::string uid;

	GateBench() {
		boot();
		register_sheet(definition());
	}
	void boot() {
		runtime.reset();
		auto config = surface_config(dir.file("ana.db"));
		config.workflow_projects = {"p1"};
		config.gates = rules;
		runtime = std::make_unique<surface::Runtime>(std::move(config), surface::RuntimeDeps{});
		runtime->take_over();
	}
	void register_sheet(const Json& body) {
		auto& book = *runtime->workflows();
		const auto rev = uid.empty() ? 0 : book.find(uid)->latest;
		const auto saved = book.save({"p1", uid, rev, "Delegation", "Revisor Delegation", body}, "owner-1").value();
		uid = saved.uid;
		LAPILLI_CHECK(book.activate(uid, saved.rev, saved.digest, "owner-1").has_value());
	}
	workflows::Gates& gates() { return *runtime->gates(); }
	std::size_t runs() {
		std::size_t out = 0;
		runtime->read([&out](LedgerTx& tx) { out = ledger::recent_runs(tx, 50).size(); });
		return out;
	}
};

} // namespace

LAPILLI_TEST("the number, the candidate and the verdicts survive a restart") {
	GateBench b;
	const auto first = b.gates().accept("p1", event(3), kOwner).value();
	LAPILLI_CHECK(b.gates().start(first.id, kFacts, kOwner).has_value());
	LAPILLI_CHECK_EQ(b.gates().judge(first.id, report(first, "running"))->status, std::string("running"));
	LAPILLI_CHECK(b.gates().held("p1", event(3)).has_value());
	LAPILLI_CHECK_EQ(b.gates().judge(first.id, report(first))->status, std::string("passed"));
	LAPILLI_CHECK(!b.gates().held("p1", event(3)).has_value());

	b.boot();
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", event(2), kOwner)), std::string("stale"));	//前に受けた番号より古い
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", event(3, 'b'), kOwner)), std::string("stale"));	//同じ番号で中身が違う
	const auto again = b.gates().accept("p1", event(4, 'a', '2', "pr.candidate"), kOwner).value();
	LAPILLI_CHECK_EQ(again.id, first.id);	//知らせの種類が違っても、同じ候補は同じ回
	LAPILLI_CHECK_EQ(b.gates().start(again.id, kFacts, kOwner)->run, b.gates().find(first.id)->run);
	LAPILLI_CHECK_EQ(b.runs(), std::size_t{1});
	LAPILLI_CHECK_EQ(again.status, std::string("passed"));
	LAPILLI_CHECK_EQ(b.gates().verdicts(first.id).size(), std::size_t{2});
	LAPILLI_CHECK_EQ(b.gates().verdicts(first.id).front().status, std::string("running"));
	LAPILLI_CHECK(!b.gates().held("p1", event(4)).has_value());
}

LAPILLI_TEST("a new candidate takes the old verdict out of force, and keeps it") {
	GateBench b;
	const auto first = b.gates().accept("p1", event(1), kOwner).value();
	LAPILLI_CHECK(b.gates().start(first.id, kFacts, kOwner).has_value());
	LAPILLI_CHECK(b.gates().judge(first.id, report(first)).has_value());
	const auto second = b.gates().accept("p1", event(2, 'b'), kOwner).value();
	LAPILLI_CHECK_EQ(second.number, std::int64_t{2});
	LAPILLI_CHECK_EQ(second.changed, Json::array({"head"}));
	LAPILLI_CHECK_EQ(second.replaced, std::vector<std::string>{b.gates().find(first.id)->run});
	LAPILLI_CHECK_EQ(second.status, std::string("unrun"));

	b.boot();
	LAPILLI_CHECK(b.gates().held("p1", event(2, 'b')).has_value());
	LAPILLI_CHECK(b.gates().held("p1", event(1)).has_value());	//前に合格した候補も、今の候補でなければ通さない
	LAPILLI_CHECK_EQ(code(b.gates().judge(first.id, report(first, "failed"))), std::string("superseded"));
	LAPILLI_CHECK_EQ(code(b.gates().start(first.id, kFacts, kOwner)), std::string());	//もう始めた回は、同じ run を返すだけ
	LAPILLI_CHECK_EQ(code(b.gates().judge(second.id, report(first))), std::string("invalid"));	//前の候補の結果を使い回せない
	LAPILLI_CHECK_EQ(b.gates().judge(second.id, report(second, "failed"))->status, std::string("failed"));
	//元の候補へ戻しても、前の合格は使わず、新しい回にする
	const auto back = b.gates().accept("p1", event(3), kOwner).value();
	LAPILLI_CHECK_EQ(back.number, std::int64_t{3});
	LAPILLI_CHECK_EQ(back.pin, first.pin);
	LAPILLI_CHECK_EQ(back.status, std::string("unrun"));
	LAPILLI_CHECK(b.gates().start(back.id, kFacts, kOwner)->run != b.gates().find(first.id)->run);
	const auto all = b.gates().attempts(first.scope);
	LAPILLI_CHECK_EQ(all.size(), std::size_t{3});
	LAPILLI_CHECK_EQ(all[0].status, std::string("passed"));
	LAPILLI_CHECK_EQ(all[1].status, std::string("failed"));
	LAPILLI_CHECK_EQ(b.gates().latest().size(), std::size_t{1});
}

LAPILLI_TEST("a notice that was accepted but not started is started once later") {
	GateBench b;
	const auto first = b.gates().accept("p1", event(1), kOwner).value();
	LAPILLI_CHECK(first.run.empty());
	b.boot();	//受けた後、始める前に落ちた
	const auto again = b.gates().accept("p1", event(1), kOwner).value();
	LAPILLI_CHECK_EQ(again.id, first.id);
	LAPILLI_CHECK(b.gates().find(first.id)->run.empty());
	const auto run = b.gates().start(first.id, kFacts, kOwner)->run;
	LAPILLI_CHECK_EQ(b.gates().start(first.id, kFacts, kOwner)->run, run);
	LAPILLI_CHECK_EQ(b.runs(), std::size_t{1});

	const auto next = b.gates().accept("p1", event(2, 'b'), kOwner).value();
	const auto newer = b.gates().accept("p1", event(3, 'c'), kOwner).value();
	LAPILLI_CHECK_EQ(code(b.gates().start(next.id, kFacts, kOwner)), std::string("superseded"));	//始める前に古くなった回は始めない
	LAPILLI_CHECK_EQ(newer.replaced, std::vector<std::string>{run});
}

LAPILLI_TEST("only the configured workflow, rule and people run the check") {
	GateBench b;
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", event(1), {"owner-1", false})), std::string("forbidden"));
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", event(1), {"reviewer-1", true})), std::string("forbidden"));
	auto other = event(1);
	other["issuer"] = "someone";
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", other, kOwner)), std::string("invalid"));
	auto tampered = event(1);
	tampered["manifest"]["changes"][0]["after"] = std::string(64, '9');
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", tampered, kOwner)), std::string("invalid"));
	const auto first = b.gates().accept("p1", event(1), kOwner).value();
	LAPILLI_CHECK_EQ(code(b.gates().start(first.id, Json::object(), kOwner)), std::string("invalid"));	//要る値が無ければ始めない
	LAPILLI_CHECK(b.gates().start(first.id, {{"size", "light"}, {"observation", "observed"}, {"head", std::string(40, '9')}}, kOwner).has_value());
	const auto run = b.gates().find(first.id)->run;
	b.runtime->read([&](LedgerTx& tx) { LAPILLI_CHECK_EQ(ledger::run(tx, run)->inputs.at("head"), Json(std::string(40, 'a'))); });	//固定した値は上書きできない
	LAPILLI_CHECK(b.gates().judge(first.id, report(first)).has_value());

	b.register_sheet(definition("だれかが書き換えた"));	//動かす版が、設定した中身と違う
	LAPILLI_CHECK_EQ(code(b.gates().accept("p1", event(2, 'b'), kOwner)), std::string("unready"));
	LAPILLI_CHECK(b.gates().held("p1", event(1)).has_value());
	b.register_sheet(definition());	//中身を戻しても、動かす版が替わったので検査し直す
	LAPILLI_CHECK(b.gates().held("p1", event(1)).has_value());
	LAPILLI_CHECK_EQ(b.gates().accept("p1", event(2), kOwner)->changed, Json::array({"workflow"}));

	b.rules.front().policy["revision"] = 2;	//決まりが変わった
	b.boot();
	LAPILLI_CHECK_EQ(b.gates().accept("p1", event(3), kOwner)->changed, Json::array({"policy"}));
}

LAPILLI_TEST("missing, unfinished and mismatched evidence is never a pass") {
	GateBench b;
	const auto first = b.gates().accept("p1", event(1), kOwner).value();
	LAPILLI_CHECK(b.gates().start(first.id, kFacts, kOwner).has_value());
	auto lacking = report(first);
	lacking["proofs"].erase("proof-integration");
	LAPILLI_CHECK_EQ(b.gates().judge(first.id, lacking)->status, std::string("unrun"));
	auto swapped = report(first);
	swapped["proofs"]["proof-integration"]["check"]["target"] = "child-a";	//別の相手の証跡
	LAPILLI_CHECK_EQ(code(b.gates().judge(first.id, swapped)), std::string("invalid"));
	LAPILLI_CHECK_EQ(code(b.gates().judge(first.id, Json::object())), std::string("invalid"));
	LAPILLI_CHECK_EQ(b.gates().find(first.id)->status, std::string("unrun"));
	LAPILLI_CHECK_EQ(b.gates().verdicts(first.id).size(), std::size_t{1});
	LAPILLI_CHECK(b.gates().held("p1", event(1)).has_value());
	LAPILLI_CHECK_EQ(b.gates().judge(first.id, report(first))->status, std::string("passed"));
	LAPILLI_CHECK_EQ(b.gates().judge(first.id, report(first))->verdicts, std::int64_t{2});	//同じ結果の知らせ直しは、数えない
}

LAPILLI_TEST("a rule cannot turn the check into an acceptance") {
	LAPILLI_CHECK(!workflows::gate_problem(rule(), "gate"));
	for (const char* key : {"merge", "formalAcceptance"}) {
		auto open = rule();
		open.policy[key] = true;
		LAPILLI_CHECK(workflows::gate_problem(open, "gate").has_value());
	}
	auto optional = rule();
	optional.policy["mandatory"] = false;
	LAPILLI_CHECK(workflows::gate_problem(optional, "gate").has_value());
	auto doubled = rule();
	doubled.policy["checks"].push_back(doubled.policy["checks"][0]);
	LAPILLI_CHECK(workflows::gate_problem(doubled, "gate").has_value());
	auto elsewhere = rule();
	elsewhere.policy["destination"]["receiptStep"] = "nowhere";
	LAPILLI_CHECK(workflows::gate_problem(elsewhere, "gate").has_value());
}

LAPILLI_TEST("operators read the gates, and a bare event is not a notice") {
	GateBench b;
	const auto first = b.gates().accept("p1", event(1), kOwner).value();
	const auto send = [&](const std::string& method, const std::string& owner) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = request.path = "/v1/ana/workflows/gates";
		if (method == "POST") {
			request.body = event(2).dump();
			request.headers = {{"host", "cc.test"}, {"sec-fetch-site", "same-origin"}, {"content-type", "application/json"}};
		}
		http::RequestContext context;
		if (!owner.empty()) context.admin_actor = web_sso::AdminActor::Allowed;
		return surface::handle(*b.runtime, {config::Mode::solo, owner.empty() ? "owner-1" : owner}, request, context);
	};
	const auto rows = [&](const std::string& owner) { return lapilli::json::parse(send("GET", owner).body).at("gates"); };
	LAPILLI_CHECK(rows("").empty());
	LAPILLI_CHECK(rows("reviewer-1").empty());	//operator だけ
	auto row = rows("owner-1").at(0);
	LAPILLI_CHECK_EQ(row.at("testStatus"), Json("unrun"));
	LAPILLI_CHECK(!row.contains("run") && !row.contains("report"));	//始めていない・判定していないことが分かる
	LAPILLI_CHECK(b.gates().start(first.id, kFacts, kOwner).has_value());
	LAPILLI_CHECK(b.gates().judge(first.id, report(first)).has_value());
	row = rows("owner-1").at(0);
	LAPILLI_CHECK_EQ(row.at("testStatus"), Json("passed"));
	LAPILLI_CHECK(row.contains("run") && row.contains("report"));
	LAPILLI_CHECK(row.at("merge") == false && row.at("formalAcceptance") == false);
	LAPILLI_CHECK(send("POST", "owner-1").status != 200);	//project と event の包みが無い通知は受けない
	LAPILLI_CHECK_EQ(b.gates().find(first.id)->sequence, std::int64_t{1});
}

LAPILLI_TEST("a verified operator posts a notice over http, then starts it once") {
	GateBench b;
	const auto send = [&](const std::string& path, const Json& body, const std::string& owner) {
		lapilli::http::ServerRequest request;
		request.method = "POST";
		request.target = request.path = path;
		request.body = body.dump();
		request.headers = {{"host", "cc.test"}, {"sec-fetch-site", "same-origin"}, {"content-type", "application/json"}};
		http::RequestContext context;
		context.admin_actor = web_sso::AdminActor::Allowed;
		return surface::handle(*b.runtime, {config::Mode::solo, owner}, request, context);
	};
	const Json notice = {{"project", "p1"}, {"event", event(1)}};
	//operator でない人は通知できない
	LAPILLI_CHECK_EQ(send("/v1/ana/workflows/gates", notice, "reviewer-1").status, 403);
	const auto accepted = send("/v1/ana/workflows/gates", notice, "owner-1");
	LAPILLI_CHECK_EQ(accepted.status, 200);
	const auto gate = lapilli::json::parse(accepted.body).at("gate");
	LAPILLI_CHECK_EQ(gate.at("testStatus"), Json("unrun"));	//受けただけでは始めない
	LAPILLI_CHECK(!gate.contains("run"));
	LAPILLI_CHECK_EQ(b.runs(), std::size_t{0});
	//同じ通知の知らせ直しは同じ回
	const auto again = send("/v1/ana/workflows/gates", notice, "owner-1");
	LAPILLI_CHECK_EQ(lapilli::json::parse(again.body).at("gate").at("id"), gate.at("id"));
	const std::string start_path = "/v1/ana/workflows/gates/" + gate.at("id").get<std::string>() + "/start";
	LAPILLI_CHECK_EQ(send(start_path, Json{{"facts", kFacts}}, "reviewer-1").status, 403);
	const auto started = send(start_path, Json{{"facts", kFacts}}, "owner-1");
	LAPILLI_CHECK_EQ(started.status, 200);
	const auto run = lapilli::json::parse(started.body).at("gate").at("run");
	//もう一度始めても同じ run (検査は 1 回だけ)
	const auto restarted = send(start_path, Json{{"facts", kFacts}}, "owner-1");
	LAPILLI_CHECK_EQ(lapilli::json::parse(restarted.body).at("gate").at("run"), run);
	LAPILLI_CHECK_EQ(b.runs(), std::size_t{1});
	LAPILLI_CHECK_EQ(send("/v1/ana/workflows/gates/nothing/start", Json{{"facts", kFacts}}, "owner-1").status, 404);
}
