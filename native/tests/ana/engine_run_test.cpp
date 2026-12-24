// Domain: ana-engine
// 運営エンジンの通常の進行と人の判断。
#include "ana/engine_bench.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;

LAPILLI_TEST("run waits for person then completes") {
	Bench b;
	const auto id = b.start().id;
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::waiting_person);
	LAPILLI_CHECK(b.provider->executes.empty());
	LAPILLI_CHECK(b.reply(DecisionChoice::allow) == AnswerOutcome::allowed);
	b.drive();
	const auto done = b.run(id);
	LAPILLI_CHECK(done.status == RunStatus::completed);
	LAPILLI_CHECK_EQ(done.met.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{2});
	LAPILLI_CHECK(b.provider->executes[0].approval_id.has_value());
	LAPILLI_CHECK(b.provider->proofs[0] == "proof-of-mika");
	LAPILLI_CHECK(!b.provider->proofs[1]);	//読取は人の委譲を使わない
}

LAPILLI_TEST("same start key makes one run") {
	Bench b;
	const auto first = b.start();
	LAPILLI_CHECK_EQ(b.start().id, first.id);
	bool refused = false;
	try {
		b.start("s2");	//同じ対象の 2 つ目
	} catch (const std::runtime_error& e) {
		refused = std::string(e.what()).starts_with("busy");
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("answers are consumed once") {
	Bench b;
	const auto id = b.start().id;
	const auto d = b.decision();
	const auto answer = [&](DecisionChoice choice, const std::string& who, bool verified = true) {
		return b.engine->answer({d.id, d.rev, choice, {who, verified}, {}}).outcome;
	};
	LAPILLI_CHECK(answer(DecisionChoice::allow, "mika", false) == AnswerOutcome::unverified);
	LAPILLI_CHECK(answer(DecisionChoice::allow, "sora") == AnswerOutcome::forbidden);
	LAPILLI_CHECK(answer(DecisionChoice::hold, "mika") == AnswerOutcome::held);
	LAPILLI_CHECK(b.kicks(id).empty());
	LAPILLI_CHECK(answer(DecisionChoice::allow, "mika") == AnswerOutcome::allowed);
	LAPILLI_CHECK(answer(DecisionChoice::allow, "mika") == AnswerOutcome::replayed);
	LAPILLI_CHECK(answer(DecisionChoice::allow, "ren") == AnswerOutcome::conflict);
	LAPILLI_CHECK(answer(DecisionChoice::deny, "mika") == AnswerOutcome::conflict);
	LAPILLI_CHECK_EQ(b.kicks(id).size(), std::size_t{1});
}

LAPILLI_TEST("deny and expiry take their own paths") {
	Bench b;
	const auto denied = b.start().id;
	LAPILLI_CHECK(b.reply(DecisionChoice::deny) == AnswerOutcome::denied);
	LAPILLI_CHECK(b.run(denied).status == RunStatus::cancelled);
	const auto expired = b.start("s2").id;
	const auto d = b.decision();
	b.clock += 86400000;
	LAPILLI_CHECK(b.engine->answer({d.id, d.rev, DecisionChoice::allow, {"mika", true}, {}}).outcome == AnswerOutcome::expired);
	LAPILLI_CHECK(b.run(expired).status == RunStatus::timed_out);
	const auto swept = b.start("s3").id;
	b.advance(86400000);
	LAPILLI_CHECK(b.run(swept).status == RunStatus::timed_out);
	LAPILLI_CHECK(b.provider->executes.empty());
}

LAPILLI_TEST("changed task revision replaces the decision") {
	Bench b;
	TaskBasis basis{"t1", "p1", "task-1", "rev-1", "登録する", {}, {{"artifact-registered", "def-1"}}, false};
	b.customize = [&](StartRequest& r) { r.basis = basis; };
	const auto run = b.start();
	const auto old = b.decision();
	basis.revision = "rev-2";
	b.engine->rebase(run.work, basis);
	LAPILLI_CHECK(b.engine->answer({old.id, old.rev, DecisionChoice::allow, {"mika", true}, {}}).outcome == AnswerOutcome::superseded);
	const auto fresh = b.decision();
	LAPILLI_CHECK_EQ(fresh.id, old.id);
	LAPILLI_CHECK_EQ(fresh.rev, old.rev + 1);
	LAPILLI_CHECK_EQ(fresh.task_revision, std::string("rev-2"));
	LAPILLI_CHECK(b.kicks(run.id).empty());
	LAPILLI_CHECK(b.reply(DecisionChoice::allow) == AnswerOutcome::allowed);
	b.drive();
	LAPILLI_CHECK(b.run(run.id).status == RunStatus::completed);
}

LAPILLI_TEST("retry needs a new approval and keeps the same idem") {
	Bench b;
	int calls = 0;
	const auto normal = b.provider->answer;
	b.provider->answer = [&](const ExecuteRequest& r) -> std::optional<Result> {
		if (r.target.pin.subject == "build.record.register" && ++calls == 1) return b.provider->failed(r, "store-busy", true);
		return normal(r);
	};
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::waiting_person);
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{1});	//待ちの間は送らない
	b.advance(30000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	const auto& second = b.provider->executes.at(1);
	LAPILLI_CHECK_EQ(second.target.attempt, std::int64_t{2});
	LAPILLI_CHECK_EQ(second.idem, b.provider->executes[0].idem);
	LAPILLI_CHECK_EQ(second.input_hash, b.provider->executes[0].input_hash);
	LAPILLI_CHECK(second.previous_kick == b.provider->executes[0].target.kick);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
}

LAPILLI_TEST("unclear effect and foreign result block") {
	Bench b;
	b.provider->answer = [&](const ExecuteRequest& r) { return std::optional(b.provider->failed(r, "effect-uncertain", false, Effect::unknown)); };
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);
	LAPILLI_CHECK_EQ(b.run(id).reason, std::string("effect-unresolved"));
	LAPILLI_CHECK(b.engine->recheck(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);	//人の操作だけでは進まない

	Bench c;
	c.provider->answer = [&](const ExecuteRequest& r) { return std::optional(c.provider->succeeded(r, "invented", Json::object(), Effect::committed)); };
	const auto other = c.start().id;
	c.reply(DecisionChoice::allow);
	c.drive();
	LAPILLI_CHECK_EQ(c.run(other).reason, std::string("bad-result"));
}

LAPILLI_TEST("pause stops sending and uses the result once on resume") {
	Bench b;
	b.hold_writes = true;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK(b.engine->pause(id, {"mika", true}).has_value());
	const auto kick = b.kicks(id).at(0).id;
	b.provider->complete(kick, b.recorded(b.provider->row(kick).request));
	b.advance(5000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::paused);
	LAPILLI_CHECK(b.kicks(id).at(0).observation == KickObservation::terminal);
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{1});
	LAPILLI_CHECK(b.engine->resume(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
}

LAPILLI_TEST("successor run does not repeat a committed write") {
	Bench b;
	TaskBasis basis{"t1", "p1", "task-1", "rev-1", "登録する", {}, {}, false};
	b.customize = [&](StartRequest& r) { r.basis = basis; };
	const auto normal = b.provider->answer;
	b.provider->answer = [&](const ExecuteRequest& r) {
		return r.target.pin.subject == "build.record.read" ? std::optional(b.provider->failed(r, "target-mismatch")) : normal(r);
	};
	const auto first = b.start();
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK(b.run(first.id).status == RunStatus::failed);
	b.provider->answer = normal;
	const auto second = b.start("s2");
	LAPILLI_CHECK_EQ(second.work, first.work);
	LAPILLI_CHECK_EQ(second.parent, first.id);
	b.drive();
	LAPILLI_CHECK(b.run(second.id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
	LAPILLI_CHECK(b.open_decisions().empty());
}
