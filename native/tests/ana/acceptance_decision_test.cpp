// Domain: ana-engine
// 受入 (QA): 始める・人の判断・結論での分岐。中継案 §12 の #15 #20 #23〜26 #36 #49〜52 と、縦断ケース 1〜3。
#include "ana/acceptance/decision_kit.hpp"

#include <thread>

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using C = DecisionChoice;
using A = AnswerOutcome;
using R = RunStatus;

LAPILLI_TEST("case 1: a fixed goal goes through two services and ends once with its conditions met") {
	Rig rig;
	auto request = rig.request();
	request.basis = task();
	const auto id = rig.start(request).id;
	rig.settle(id);
	rig.audit();
	const auto run = rig.run(id);
	LAPILLI_CHECK(run.status == R::completed);
	LAPILLI_CHECK_EQ(rig.kiln().committed(), 1);
	LAPILLI_CHECK_EQ(rig.atlas().called.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.count(id, "run.completed"), std::int64_t{1});
	//再開に要る事は Cc の台帳だけにある: 固定した版・工程・試行・遷移の理由
	LAPILLI_CHECK_EQ(run.pins.size(), std::size_t{2});
	LAPILLI_CHECK(!run.flow_digest.empty() && run.finished_at.has_value());
	//呼び出しの記録は要求の数と同じ。資格の値はどこにも残らない
	LAPILLI_CHECK_EQ(rig.count(id, "call"), rig.kiln().requests + rig.atlas().requests);
	std::string all = to_json(run).dump();
	for (const auto& entry : rig.history("")) all += entry.body.dump();
	for (const auto& kick : rig.kicks(id)) all += to_json(kick).dump();
	LAPILLI_CHECK(all.find("SECRET-PROOF") == std::string::npos);
}

LAPILLI_TEST("#15 a person state shows a card and sends nothing until the person acts") {
	Rig rig(with_sign_off());
	const auto id = rig.begin_run();
	rig.drive();
	LAPILLI_CHECK(rig.kiln().called.empty());
	LAPILLI_CHECK(rig.allow(id) == A::allowed);
	rig.drive();
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("sign"));
	const auto sent = rig.kiln().requests + rig.atlas().requests;
	rig.pass(60000);
	LAPILLI_CHECK_EQ(rig.kiln().requests + rig.atlas().requests, sent);
	LAPILLI_CHECK(rig.run(id).status == R::waiting_person);
	LAPILLI_CHECK_EQ(rig.card(id).command, std::string("受け取る"));
	LAPILLI_CHECK(rig.allow(id) == A::allowed);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	rig.audit();
}

LAPILLI_TEST("#20 only an accepted cause starts a run, once per entity") {
	Rig rig;
	const auto refused = [&](StartRequest request, const std::string& code) {
		const auto out = rig.engine->start(request);
		LAPILLI_CHECK(!out.has_value());
		LAPILLI_CHECK_EQ(out.error().code, code);
	};
	auto stranger = rig.request();
	stranger.person = {"zero", true};
	refused(stranger, "forbidden");
	auto unproven = rig.request();
	unproven.person.verified = false;
	refused(unproven, "forbidden");
	for (const char* by : {"event", "schedule", "service", ""}) {
		auto other = rig.request();
		other.by = by;
		refused(other, "invalid");
	}
	auto unknown = rig.request();
	unknown.flow = "from-a-notice";
	refused(unknown, "unknown-flow");
	LAPILLI_CHECK(rig.read([](LedgerTx& tx) { return ledger::recent_runs(tx, 10); }).empty());

	const auto id = rig.begin_run("k1", "b1");
	LAPILLI_CHECK_EQ(rig.begin_run("k1", "b1"), id);	//同じ開始は同じ run
	refused(rig.request("k2", "b1"), "busy");
	auto twisted = rig.request("k1", "b1");
	twisted.inputs["lot"] = 4;
	refused(twisted, "conflict");
	LAPILLI_CHECK(rig.begin_run("k3", "b2") != id);	//別の対象は並んで進む
	(void)rig.engine->cancel(id, kNagi, "stop");
	LAPILLI_CHECK(rig.begin_run("k4", "b1") != id);	//終われば次を始められる
	rig.audit();
}

LAPILLI_TEST("#23 the outcome picks the way and its refs feed the next question") {
	Rig rig;
	rig.kiln().behave = [&](const ExecuteRequest& r) { return std::optional(rig.kiln().good(r, "kept", {{"shelf", "old-7"}})); };
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK_EQ(rig.atlas().called.at(0).args.at("shelf").get<std::string>(), std::string("old-7"));
	LAPILLI_CHECK_EQ(rig.atlas().called.at(0).args.at("commit").get<std::string>(), kCommit);
	//結論 kept は条件 placed を満たさないので、最後まで来ても完了にしない
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	rig.audit();
}

LAPILLI_TEST("#24 a result outside the declared types blocks the run") {
	const std::vector<std::pair<std::string, std::function<void(Result&)>>> cases{
		{"unknown outcome", [](Result& r) { r.outcome = "stacked"; }},
		{"extra ref", [](Result& r) { r.refs["url"] = "x"; }},
		{"missing ref", [](Result& r) { r.refs.erase("lot"); }},
		{"wrong type", [](Result& r) { r.refs["lot"] = "3"; }},
		{"unknown state", [](Result& r) { r.entities[0].state = "glowing"; }},
		{"missing entity", [](Result& r) { r.entities.clear(); }},
		{"other kick", [](Result& r) { r.kick = "kick-0"; }},
		{"other attempt", [](Result& r) { r.attempt = 2; }},
	};
	for (const auto& [name, twist] : cases) {
		Rig rig;
		rig.kiln().behave = [&](const ExecuteRequest& r) {
			auto out = rig.placed(r);
			twist(out);
			return std::optional(out);
		};
		const auto id = rig.begin_run();
		rig.allow(id);
		for (int i = 0; i < 5; ++i) rig.pass(10000);
		const auto run = rig.run(id);
		if (run.status != R::blocked || run.state != "place" || !rig.atlas().called.empty())
			throw lapilli::test::Failure(name + ": " + std::string(name_of(run.status)) + " at " + run.state);
		rig.audit();
	}
}

LAPILLI_TEST("#26 only a retryable failure without effect earns a new attempt, within the limit") {
	struct Case {
		std::string name;
		std::function<Result(Rig&, const ExecuteRequest&)> end;
		R status;
	};
	const std::vector<Case> once{
		{"not retryable", [](Rig& g, const auto& r) { return g.kiln().bad(r, "bad-lot"); }, R::failed},
		{"timed out", [](Rig& g, const auto& r) { return g.kiln().make(r, ExecStatus::timed_out); }, R::timed_out},
		{"partial", [](Rig& g, const auto& r) { return g.kiln().bad(r, "half-placed", false, Effect::partial); }, R::blocked},
		{"unknown effect", [](Rig& g, const auto& r) { return g.kiln().bad(r, "effect-uncertain", false, Effect::unknown); }, R::blocked},
		{"claims a retry the declaration forbids", [](Rig& g, const auto& r) { return g.kiln().bad(r, "bad-lot", true); }, R::blocked},
	};
	for (const auto& c : once) {
		Rig rig;
		rig.kiln().behave = [&](const ExecuteRequest& r) { return std::optional(c.end(rig, r)); };
		const auto id = rig.begin_run();
		rig.settle(id, 20);
		rig.audit();
		if (rig.run(id).status != c.status || rig.kiln().called.size() != 1) throw lapilli::test::Failure(c.name + ": " + std::string(name_of(rig.run(id).status)));
	}

	Rig rig;
	rig.kiln().behave = [&](const ExecuteRequest& r) { return std::optional(rig.kiln().bad(r, "shelf-busy", true)); };
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK_EQ(rig.cards(id).size(), std::size_t{1});	//新しい試行には新しい許可が要る
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::failed);
	const auto& sent = rig.kiln().called;
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{3});
	for (std::size_t i = 1; i < sent.size(); ++i) {
		LAPILLI_CHECK_EQ(sent[i].idem, sent[0].idem);
		LAPILLI_CHECK_EQ(sent[i].input_hash, sent[0].input_hash);
		LAPILLI_CHECK_EQ(sent[i].target.attempt, static_cast<std::int64_t>(i + 1));
		LAPILLI_CHECK(sent[i].previous_kick == sent[i - 1].target.kick);
		LAPILLI_CHECK(sent[i].approval_id != sent[i - 1].approval_id);
	}
	rig.audit();
}

LAPILLI_TEST("#36 a person cannot turn an unconfirmed effect into a fact") {
	Rig rig;
	rig.kiln().wires = {Site::Wire::reply_lost};
	rig.kiln().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.kiln().blind = true;
	rig.kiln().durable = false;
	for (int i = 0; i < 12; ++i) rig.pass(30000);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	const auto used = rig.kicks(id).size();
	for (const auto choice : {C::allow, C::deny, C::hold}) {
		const auto key = rig.run(id).step.decision;
		const auto d = rig.read([&](LedgerTx& tx) { return ledger::decision(tx, key); });
		if (d) (void)rig.answer(*d, choice);
	}
	(void)rig.engine->recheck(id, kNagi);
	for (int i = 0; i < 12; ++i) rig.pass(30000);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	LAPILLI_CHECK_EQ(rig.kicks(id).size(), used);
	LAPILLI_CHECK(rig.kiln().called.size() == 1 && rig.atlas().called.empty());
	rig.audit();
}

LAPILLI_TEST("#49 stop right after the approval: one card, no Execute until the same person signs in, then one effect") {
	Rig rig;
	rig.roles.insert("sora/operator/garden");
	const auto id = rig.begin_run();
	LAPILLI_CHECK(rig.allow(id) == A::allowed);
	rig.boot(false);
	for (int i = 0; i < 4; ++i) rig.pass(10000);
	LAPILLI_CHECK(rig.run(id).status == R::waiting_person && rig.run(id).reason == "reauth");
	LAPILLI_CHECK(rig.kiln().called.empty());
	LAPILLI_CHECK_EQ(rig.count(id, "decision.opened"), std::int64_t{1});
	//ほかの人が認証しても、その人の委譲では送らない
	rig.vault.people = {"sora", "toki"};
	(void)rig.engine->reauthenticate(id, {"sora", true});
	(void)rig.engine->reauthenticate(id, kToki);
	rig.pass(1000);
	LAPILLI_CHECK(rig.kiln().called.empty());
	rig.vault.people = {"nagi"};
	LAPILLI_CHECK(!rig.engine->reauthenticate(id, {"nagi", false}).has_value());
	LAPILLI_CHECK(rig.engine->reauthenticate(id, kNagi).has_value());
	rig.drive();
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.kiln().committed(), 1);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	rig.audit();
}

LAPILLI_TEST("#49 signing in again does not revive an approval that lapsed or that no longer fits") {
	for (const bool lapses : {true, false}) {
		Rig rig;
		auto request = rig.request();
		request.basis = task();
		const auto run = rig.start(request);
		rig.allow(run.id);
		rig.boot(false);
		rig.drive();
		if (lapses) rig.clock += 3600000;
		else rig.engine->rebase(run.work, task("rev-b"));
		rig.vault.people = {"nagi"};
		(void)rig.engine->reauthenticate(run.id, kNagi);
		rig.drive();
		LAPILLI_CHECK(rig.kiln().called.empty());
		LAPILLI_CHECK_EQ(rig.cards(run.id).size(), std::size_t{1});
		LAPILLI_CHECK(rig.kicks(run.id).at(0).disposition == KickDisposition::withdrawn_before_send);
		rig.audit();
	}
}

LAPILLI_TEST("#50 answers from two screens: one kick, the same choice repeats, others conflict") {
	Rig rig;
	const auto id = rig.begin_run();
	const auto d = rig.card(id);
	LAPILLI_CHECK(rig.answer(d, C::hold) == A::held);
	LAPILLI_CHECK_EQ(rig.cards(id).size(), std::size_t{1});
	std::vector<A> seen(8);
	{
		std::vector<std::jthread> hands;
		for (std::size_t i = 0; i < seen.size(); ++i) {
			hands.emplace_back([&, i] { seen[i] = rig.answer(d, i % 4 == 3 ? C::deny : C::allow, i % 2 == 0 ? kToki : Person{"sora", true}); });
		}
	}
	LAPILLI_CHECK_EQ(std::ranges::count(seen, A::allowed) + std::ranges::count(seen, A::denied), std::ptrdiff_t{1});
	for (const auto out : seen) LAPILLI_CHECK(out == A::allowed || out == A::denied || out == A::replayed || out == A::conflict);
	LAPILLI_CHECK(rig.kicks(id).size() <= 1);
	rig.settle(id);
	LAPILLI_CHECK(rig.kiln().called.size() <= 1);
	rig.audit();
}
