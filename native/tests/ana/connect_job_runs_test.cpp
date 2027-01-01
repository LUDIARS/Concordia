// Domain: ana-engine
// 登録した仕事を頼む段: 本物の実行の台帳につなぎ、起動役とランナーだけを偽物にする。
#include "ana/surface/views.hpp"
#include "ana/surface_bench.hpp"
#include "session_runs_support.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

Json definition_of(const Json& with) {
	Json bound = Json::object();
	for (const auto& [name, value] : with.items()) bound[name] = {{"const", value}};
	const Json decision = {{"role", "reviewer"}, {"command", "この出来でよい"}, {"reason", "人が見て確かめる"}, {"expiresMs", 86400000}};
	return {{"inputs", Json::object()}, {"initial", "shoot"},
		{"states", Json::array({{{"id", "shoot"}, {"summary", "撮影する"}, {"ask", "session-run.start"}, {"version", "1.1.0"}, {"with", bound}, {"maxVisits", 2},
									{"result", {{"finished", "look"}, {"failed", "again"}, {"cancelled", "stopped"}, {"timed_out", "failed"}}}},
			{{"id", "look"}, {"summary", "出来を見る"}, {"decision", decision}, {"maxVisits", 2}, {"result", {{"approved", "done"}, {"denied", "shoot"}, {"expired", "stopped"}}}},
			{{"id", "again"}, {"summary", "やり直すかを決める"}, {"decision", decision}, {"maxVisits", 2}, {"result", {{"approved", "shoot"}, {"denied", "stopped"}, {"expired", "stopped"}}}},
			{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}, {{"id", "failed"}, {"summary", "失敗"}, {"end", "failed"}}})},
		{"criteria", Json::array()}};
}

struct JobBench {
	concordia::test::RunWorld world;
	concordia::test::FakeProvider cloud;
	concordia::test::FakeLauncher launcher{world, cloud};
	SurfaceBench bench;
	std::string uid;
	std::string digest;
	Json bend = Json::object();	//段に書く値のうち、登録と違える所
	Json retry;	//段に書く出し直し。空なら書かない
	std::function<void(Json&)> shape = [](Json&) {};	//定義への手直し
	Json inputs = Json::object();	//始める時の値
	Json split = Json::object();	//段に足す、失敗のわけごとの行き先

	explicit JobBench(bool open = true, const std::string& owner = "owner-1", const Json& workflow = concordia::test::workflow_form())
		: bench([&](surface::Config& config, surface::RuntimeDeps& deps) {
			  config.workflow_projects = {"p1"};
			  config.job_projects = {"p1"};
			  config.unattended_jobs = open;
			  deps.jobs = world.ledger.get();
			  deps.owner = owner;
			  deps.now = [this] { return world.net.now; };
		  }) {
		world.ready(workflow);
	}
	workflows::Booked<workflows::Entry> publish() {
		auto& book = *bench.runtime->workflows();
		const auto presets = bench.runtime->job_presets();
		auto with = presets.at(0).at("with");
		with.update(bend);
		auto definition = definition_of(with);
		definition["states"][0]["result"].update(split);
		if (!retry.is_null()) definition["states"][0]["retry"] = retry;
		shape(definition);
		auto saved = book.save({"p1", {}, 0, "studio", "撮影の確認", std::move(definition)}, "owner-1").value();
		uid = saved.uid;
		digest = saved.digest;
		return book.activate(uid, 1, digest, "owner-1");
	}
	std::string start(const std::string& key = "s1") {
		StartRequest request;
		request.project = "p1";
		request.flow = uid;
		request.flow_digest = digest;
		request.start_key = key;
		request.person = {"owner-1", true};
		request.title = "撮影";
		request.inputs = inputs;
		const auto id = bench.runtime->engine().start(request).value().run.id;
		bench.runtime->tick();
		return id;
	}
	//時を進めて 1 回り
	void later(std::int64_t ms = 6000) {
		world.net.now += ms;
		bench.runtime->tick();
	}
	std::size_t requests() { return world.admin_view().at("runs").size(); }
	//要求に付いた、実行・工程・試行の番号。古い順
	Json attempts() {
		Json out = Json::array();
		const auto view = world.admin_view();
		for (const auto& run : view.at("runs")) out.insert(out.begin(), run.at("workflowAttempt"));
		return out;
	}
	std::string last_state() { return world.admin_view().at("runs").at(0).at("state"); }
	//起動を許された後で、起動口に断られる
	void refuse(const std::string& reason) {
		const auto ask = concordia::test::FakeLauncher::ask_of(world.reserved().at(0));
		LAPILLI_CHECK(world.site("site-a", "POST", "/launch", ask).body.at("granted").get<bool>());
		const Json receipt = {{"schemaVersion", 1}, {"attemptId", ask.at("attemptId")}, {"result", "refused"}, {"reason", reason}};
		LAPILLI_CHECK(world.site("site-a", "POST", "/receipt", receipt).body.at("recorded").get<bool>());
	}
	//予約された物を起動し、ランナーが受けて動かす
	concordia::test::FakeRunner runner() {
		launcher.tick();
		return {world, cloud.sessions.back()};
	}
};

} // namespace

LAPILLI_TEST("closed unless the setting opens it") {
	JobBench b(false);
	const auto refused = b.publish();
	LAPILLI_CHECK_EQ(refused.error().code, std::string("unready"));
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{0});
}

LAPILLI_TEST("only what was registered is started, and only once") {
	//登録の外と、違う版は、台帳が断る。近い物に読み替えない
	for (const auto& [field, value] : {std::pair{"workflow", "not-registered"}, {"version", "999"}, {"operation", "other"}, {"target", "elsewhere"}}) {
		JobBench b;
		b.bend = {{field, value}};
		LAPILLI_CHECK(b.publish().has_value());
		const auto id = b.start();
		b.later();
		LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
		LAPILLI_CHECK_EQ(b.last_state(), std::string("denied"));
		b.launcher.tick();
		LAPILLI_CHECK_EQ(b.cloud.calls, 0);
	}
	//同じ鍵・同じ入力の二度目は、前の 1 件が返るだけ
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	LAPILLI_CHECK_EQ(b.start(), id);
	b.launcher.tick();
	b.later();
	b.launcher.tick();
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	LAPILLI_CHECK_EQ(b.cloud.calls, 1);
	//始める権限の無い人では、実行もできない
	JobBench c;
	LAPILLI_CHECK(c.publish().has_value());
	StartRequest request;
	request.project = "p1";
	request.flow = c.uid;
	request.flow_digest = c.digest;
	request.start_key = "s1";
	request.person = {"visitor-1", true};
	request.title = "撮影";
	LAPILLI_CHECK_EQ(c.bench.runtime->engine().start(request).error().code, std::string("forbidden"));
	c.bench.runtime->tick();
	LAPILLI_CHECK_EQ(c.requests(), std::size_t{0});
}

LAPILLI_TEST("a registered job runs once, and a person sends it back") {
	JobBench b;
	const auto services = b.bench.runtime->services();
	const auto& jobs = *std::ranges::find_if(services, [](const auto& status) { return status.view.service == kJobService; });
	LAPILLI_CHECK(jobs.writes_open && jobs.registered);
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	for (int i = 0; i < 3; ++i) b.later();	//待つ間に聞き直しても、要求は増えない
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	for (const auto choice : {DecisionChoice::deny, DecisionChoice::allow}) {
		auto runner = b.runner();
		LAPILLI_CHECK_EQ(runner.claim(), std::string());
		LAPILLI_CHECK_EQ(runner.work.at("workflowAttempt").at("attempt").get<int>(), choice == DecisionChoice::deny ? 1 : 2);	//ランナーが受け取る番号
		LAPILLI_CHECK_EQ(runner.report().status, 200);
		b.later();
		LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("shoot"));	//終わるまでは進まない
		LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
		b.later();
		LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("look"));
		LAPILLI_CHECK(b.bench.answer(choice) != AnswerOutcome::forbidden);
		b.bench.runtime->tick();
	}
	LAPILLI_CHECK(b.bench.run(id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{2});	//戻した分だけ、もう 1 回
	LAPILLI_CHECK_EQ(b.attempts(), Json::array({{{"workflowRunId", id}, {"nodeId", "shoot"}, {"attempt", 1}}, {{"workflowRunId", id}, {"nodeId", "shoot"}, {"attempt", 2}}}));
	LAPILLI_CHECK_EQ(b.world.starts.load(), 2);
}

LAPILLI_TEST("refusals of the ledger are not tried again") {
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	LAPILLI_CHECK_EQ(b.world.human("workflows/studio-shot/state", Json{{"enabled", false}}).status, 200);
	const auto id = b.start();
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
	LAPILLI_CHECK_EQ(b.last_state(), std::string("denied"));
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	LAPILLI_CHECK(b.bench.runtime->job_presets().empty());	//止めた仕事は選ばせない

	JobBench stranger(true, "someone-else");
	LAPILLI_CHECK(stranger.publish().has_value());
	const auto other = stranger.start();
	stranger.later();
	LAPILLI_CHECK_EQ(stranger.bench.run(other).state, std::string("again"));	//持ち主が始めた run だけ
	LAPILLI_CHECK_EQ(stranger.last_state(), std::string("denied"));
}

LAPILLI_TEST("a failed job goes back only when it was cleaned up") {
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	auto first = b.runner();
	LAPILLI_CHECK_EQ(first.claim(), std::string());
	LAPILLI_CHECK_EQ(first.finish_status(Json{{"outcome", "failed"}, {"exitCode", 1}}), std::string("accepted"));
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});	//勝手にはやり直さない
	LAPILLI_CHECK(b.bench.answer(DecisionChoice::allow) != AnswerOutcome::forbidden);
	b.bench.runtime->tick();
	auto second = b.runner();
	LAPILLI_CHECK_EQ(second.claim(), std::string());
	LAPILLI_CHECK_EQ(second.finish_status(Json{{"cleanup", {{"state", "leftover"}, {"remaining", 2}}}}), std::string("accepted"));
	b.later();
	LAPILLI_CHECK(b.bench.run(id).status == RunStatus::blocked);	//動いた物が残っているうちは、次へ進めない
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{2});
}

LAPILLI_TEST("losing sight is neither a failure nor a new job") {
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	auto runner = b.runner();
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	b.later();
	b.world.net.now += 6 * concordia::test::kRunMinute;	//報告が途絶えた
	b.world.ledger->sweep();
	for (int i = 0; i < 4; ++i) b.later(60000);
	LAPILLI_CHECK_EQ(b.last_state(), std::string("unknown"));
	LAPILLI_CHECK(!is_terminal(b.bench.run(id).status));
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("shoot"));
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	const auto request = b.world.admin_view().at("runs").at(0).at("requestId").get<std::string>();
	LAPILLI_CHECK_EQ(b.world.human("requests/" + request + "/resolve", Json{{"conclusion", "succeeded"}}).status, 200);
	LAPILLI_CHECK(b.bench.runtime->engine().recheck(id, {"owner-1", true}).has_value());	//人が結論を書いたので、確かめ直すと進む
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("look"));
}

LAPILLI_TEST("cancelling reaches the runner and waits for it") {
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	auto runner = b.runner();
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	b.later();
	LAPILLI_CHECK(b.bench.runtime->engine().cancel(id, {"owner-1", true}, "requested").has_value());
	b.later();
	LAPILLI_CHECK(b.bench.run(id).status == RunStatus::cancelling);	//止まったと確かめるまで取消にしない
	LAPILLI_CHECK(runner.report().body.at("cancel").get<bool>());
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"outcome", "cancelled"}, {"exitCode", nullptr}}), std::string("accepted"));
	b.later();
	b.later(60000);
	LAPILLI_CHECK(b.bench.run(id).status == RunStatus::cancelled);

	JobBench early;
	LAPILLI_CHECK(early.publish().has_value());
	const auto waiting = early.start();
	LAPILLI_CHECK(early.bench.runtime->engine().cancel(waiting, {"owner-1", true}, "requested").has_value());
	early.later();
	early.later();
	LAPILLI_CHECK(early.bench.run(waiting).status == RunStatus::cancelled);
	early.launcher.tick();
	LAPILLI_CHECK_EQ(early.cloud.calls, 0);	//起動の前なら、起動口を呼ばせない
}

LAPILLI_TEST("nobody launched it in time") {
	JobBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	b.world.net.now += 16 * concordia::test::kRunMinute;
	b.world.ledger->sweep();
	b.later();
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));	//勝手に出し直さない
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	const auto view = surface::run_view(*b.bench.runtime, id).value();
	LAPILLI_CHECK_EQ(view.at("kicks").at(0).at("agentSummary").get<std::string>(), std::string("15 分以内に起動されなかった"));
	LAPILLI_CHECK_EQ(view.at("kicks").at(0).at("effect").get<std::string>(), std::string("none"));
}

LAPILLI_TEST("a refused launch is told apart from a job that ran and failed") {
	for (const auto& [reason, text] : {std::pair{"usage_limit", "起動先の使用量の上限で、起動を断られた"}, {"rejected", "起動先が起動を断った"}, {"unavailable", "起動先に頼めなかった"}}) {
		JobBench b;
		b.retry = {{"maxAttempts", 3}, {"backoffMs", 1000}};
		LAPILLI_CHECK(b.publish().has_value());
		const auto id = b.start();
		b.refuse(reason);
		for (int i = 0; i < 4; ++i) b.later();
		LAPILLI_CHECK_EQ(b.last_state(), std::string("failed"));
		LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
		LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});	//断られた物を、勝手に出し直さない
		const auto kick = surface::run_view(*b.bench.runtime, id).value().at("kicks").at(0);
		LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("launch-refused"));
		LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("none"));
		LAPILLI_CHECK_EQ(kick.at("agentSummary").get<std::string>(), std::string(text));
	}
}

LAPILLI_TEST("retry starts another session only when none was started") {
	//起動を許した後は、始まったと見えなくても、セッションはできているかもしれない
	JobBench b;
	b.retry = {{"maxAttempts", 3}, {"backoffMs", 1000}};
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	for (int i = 0; i < 4; ++i) {
		b.launcher.tick();
		b.later(16 * concordia::test::kRunMinute);
		b.later();
	}
	LAPILLI_CHECK_EQ(b.last_state(), std::string("expired"));
	LAPILLI_CHECK_EQ(b.cloud.calls, 1);
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{1});
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
	LAPILLI_CHECK_EQ(surface::run_view(*b.bench.runtime, id).value().at("kicks").at(0).at("error").get<std::string>(), std::string("start-not-seen"));

	//起動を許す前に切れた物は、何も始まっていないと決まっている。retry を書いてあれば、書いた回数まで出し直す
	JobBench early;
	early.retry = b.retry;
	LAPILLI_CHECK(early.publish().has_value());
	const auto waiting = early.start();
	for (int i = 0; i < 5; ++i) {
		early.later(16 * concordia::test::kRunMinute);
		early.later();
	}
	LAPILLI_CHECK_EQ(early.requests(), std::size_t{3});
	LAPILLI_CHECK_EQ(early.cloud.calls, 0);
	LAPILLI_CHECK_EQ(early.bench.run(waiting).state, std::string("again"));
}

LAPILLI_TEST("a flow may take another way for one reason of a failure") {
	for (const bool refused : {true, false}) {
		JobBench b;
		b.split = {{"launch-refused", "look"}};
		LAPILLI_CHECK(b.publish().has_value());
		const auto id = b.start();
		if (refused) {
			b.refuse("usage_limit");
		} else {
			auto runner = b.runner();
			LAPILLI_CHECK_EQ(runner.claim(), std::string());
			LAPILLI_CHECK_EQ(runner.finish_status(Json{{"outcome", "failed"}, {"exitCode", 1}}), std::string("accepted"));
		}
		b.later();
		LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string(refused ? "look" : "again"));
	}
	//起こらないわけは書けない
	JobBench b;
	b.split = {{"no-such-reason", "look"}};
	LAPILLI_CHECK_EQ(b.publish().error().code, std::string("unready"));
}

namespace {

const std::string kAnswerCommit(40, 'c');
//頼みの文・対象・前の答えを受ける登録
Json answering() {
	return concordia::test::workflow_form({{"operations", Json::array({concordia::test::capture_operation({{"operation", "answer"}, {"inputKeys", {"item", "previous", "task"}}})})}});
}
//書く → 見直す → 人が見る。見直す段は、書いた答えの場所を受ける
void two_asks(Json& definition) {
	definition["texts"] = {{"write", "2 と 3 を足す"}, {"review", "前の答えを見直す"}};
	auto review = definition["states"][0];
	definition["states"][0]["with"]["task"] = {{"text", "write"}};
	definition["states"][0]["result"]["finished"] = "review";
	review["id"] = "review";
	review["with"]["task"] = {{"text", "review"}};
	review["with"]["previous"] = {{"ref", "answer"}};
	definition["states"].push_back(review);
}
Json answered(const std::string& commit) {
	return {{"evidence", {{"repository", "K/results"}, {"ref", "claude/run-1"}, {"commit", std::string(40, 'd')}, {"files", {{"ref", "claude/run-1-files"}, {"commit", commit}, {"count", 1}}}}}};
}

} // namespace

LAPILLI_TEST("a step asks in words, and the next step gets the place of the answer") {
	JobBench b(true, "owner-1", answering());
	b.shape = two_asks;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	auto first = b.runner();
	LAPILLI_CHECK_EQ(first.claim(), std::string());
	LAPILLI_CHECK_EQ(first.work.at("input"), Json({{"previous", ""}, {"task", "2 と 3 を足す"}}));
	LAPILLI_CHECK_EQ(first.finish_status(answered(kAnswerCommit)), std::string("accepted"));
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("review"));
	auto second = b.runner();
	LAPILLI_CHECK_EQ(second.claim(), std::string());
	const auto place = "K/results claude/run-1-files " + kAnswerCommit;
	LAPILLI_CHECK_EQ(second.work.at("input"), Json({{"previous", place}, {"task", "前の答えを見直す"}}));
	//運営エンジンの記録には、文は残らない。人には答えの場所を見せる
	const auto view = surface::run_view(*b.bench.runtime, id).value();
	LAPILLI_CHECK(!view.dump().contains("2 と 3 を足す"));
	LAPILLI_CHECK_EQ(view.at("kicks").at(0).at("answerPlace").get<std::string>(), place);
	LAPILLI_CHECK_EQ(second.finish_status(), std::string("accepted"));	//2 つ目は答えを置かなかった
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("look"));
	LAPILLI_CHECK(!b.bench.run(id).refs.contains("answer"));	//前の段の答えを、今の答えに見せない
}

LAPILLI_TEST("a person who decides sees where the last answer is") {
	JobBench b(true, "owner-1", answering());
	b.shape = [](Json& definition) {
		definition["texts"] = {{"write", "足す"}};
		definition["states"][0]["with"]["task"] = {{"text", "write"}};
	};
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	auto runner = b.runner();
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	auto over = answered(kAnswerCommit);
	over["answer"] = {{"text", "5"}, {"bytes", 1}, {"cut", false}};
	LAPILLI_CHECK_EQ(runner.finish_status(over), std::string("accepted"));
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("look"));
	const auto view = surface::run_view(*b.bench.runtime, id).value();
	const auto open = surface::decisions_view(*b.bench.runtime, {}).at("decisions");
	LAPILLI_CHECK_EQ(open.size(), std::size_t{1});
	for (const auto& decision : {open.at(0), view.at("decisions").at(0)}) {
		const auto& row = decision.at("request").back();
		LAPILLI_CHECK_EQ(row.at("value").get<std::string>(), "K/results claude/run-1-files " + kAnswerCommit);
		LAPILLI_CHECK_EQ(row.at("answerOf"), view.at("kicks").at(0).at("request"));
		LAPILLI_CHECK_EQ(row.at("kept"), Json({{"state", "kept"}, {"bytes", 1}, {"cut", false}}));	//文は、仕事の画面だけが読む
	}
}

LAPILLI_TEST("words come only from the definition, and only as the ledger takes them") {
	const auto refused = [](const std::function<void(Json&)>& change) {
		JobBench b(true, "owner-1", answering());
		b.shape = [&change](Json& definition) {
			two_asks(definition);
			definition["texts"].erase("write");
			definition["states"][0]["with"].erase("task");
			change(definition);
		};
		LAPILLI_CHECK_EQ(b.publish().error().code, std::string("unready"));
	};
	refused([](Json& f) { f["states"][0]["with"]["task"] = {{"const", std::string(64, 'a')}}; });
	refused([](Json& f) { f["states"][0]["with"]["item"] = {{"text", "review"}}; });
	refused([](Json& f) {
		f["inputs"] = {{"words", {{"type", "hash"}, {"required", true}}}};
		f["states"][0]["with"]["task"] = {{"input", "words"}};
	});
	//長い文は、登録がその欄に許した時だけ届く。許していなければ台帳が断り、何も起動しない
	const auto said = std::string(12000, 'x') + "\n終わり";
	const auto lengthy = [&said](Json& definition) {
		two_asks(definition);
		definition["texts"]["write"] = said;
	};
	JobBench b(true, "owner-1", answering());
	b.shape = lengthy;
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	b.later();
	LAPILLI_CHECK_EQ(b.bench.run(id).state, std::string("again"));
	LAPILLI_CHECK_EQ(surface::run_view(*b.bench.runtime, id).value().at("kicks").at(0).at("error").get<std::string>(), std::string("not-allowed"));
	auto roomy = answering();
	roomy["operations"][0]["textKeys"] = {"task"};
	JobBench d(true, "owner-1", roomy);
	d.shape = lengthy;
	LAPILLI_CHECK(d.publish().has_value());
	(void)d.start();
	auto runner = d.runner();
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.work.at("input").at("task").get<std::string>(), said);
	//文を受けない登録では、台帳が断る
	JobBench c;
	c.shape = [](Json& definition) {
		definition["texts"] = {{"write", "足す"}};
		definition["states"][0]["with"]["task"] = {{"text", "write"}};
	};
	LAPILLI_CHECK(c.publish().has_value());
	const auto other = c.start();
	c.later();
	LAPILLI_CHECK_EQ(c.bench.run(other).state, std::string("again"));
	LAPILLI_CHECK_EQ(surface::run_view(*c.bench.runtime, other).value().at("kicks").at(0).at("agentSummary").get<std::string>(), std::string("登録に無い入力か、登録が受けない長さの入力"));
}

LAPILLI_TEST("an answer of another run is not handed on") {
	JobBench b(true, "owner-1", answering());
	b.shape = [](Json& definition) {
		definition["inputs"] = {{"from", {{"type", "commit"}, {"required", true}}}};
		definition["texts"] = {{"write", "読む"}};
		definition["states"][0]["with"]["task"] = {{"text", "write"}};
		definition["states"][0]["with"]["previous"] = {{"input", "from"}};
	};
	b.inputs = {{"from", kAnswerCommit}};
	LAPILLI_CHECK(b.publish().has_value());
	const auto id = b.start();
	b.later();
	LAPILLI_CHECK(b.bench.run(id).status == RunStatus::blocked);
	LAPILLI_CHECK_EQ(b.requests(), std::size_t{0});
}
