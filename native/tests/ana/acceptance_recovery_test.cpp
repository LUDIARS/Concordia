// Domain: ana-engine
// 受入 (QA): 途絶・取消・復旧。中継案 §12 の #7 #8 #16 #25 #27 #38〜48 #53 #54、縦断ケース 3・4、台帳の停止点の総当たり。
#include "ana/acceptance/rig.hpp"

#include <sstream>

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using C = DecisionChoice;
using A = AnswerOutcome;
using R = RunStatus;
using Wire = Site::Wire;

namespace {

//棚に置く依頼が、受け付けられて動いている所まで進める
std::string moving(Rig& rig) {
	rig.kiln().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	return id;
}
std::string active(Rig& rig, const std::string& run) { return rig.run(run).active_kick; }
//置いた後に人の受け取りを待つ。その間 run は開いたまま
Json with_sign_off() {
	auto flow = input("flow-shelve");
	flow["states"][1]["result"]["seen"] = "sign";
	flow["states"].push_back({{"id", "sign"}, {"summary", "人が見て受け取る"},
		{"decision", {{"role", "keeper"}, {"command", "受け取る"}, {"reason", "人の目で確かめる"}, {"expiresMs", 3600000}}},
		{"result", {{"approved", "finished"}, {"denied", "halted"}, {"expired", "late"}}}});
	return flow;
}
Json with_mirror(Json flow) {
	flow["states"][1]["fallback"]["readSubject"] = "shelf.mirror.read";
	return flow;
}
//見えなくなった棚を見つけられず、もう一度置く
Json with_second_try() {
	auto flow = input("flow-shelve");
	flow["states"][0]["maxVisits"] = 2;
	flow["states"][1]["maxVisits"] = 2;
	flow["states"][1]["result"]["missing"] = "place";
	return flow;
}

}

//--- 途絶と照会

LAPILLI_TEST("#7 a request that may have been sent is unknown, not failed, and is asked about") {
	Rig rig;
	rig.kiln().wires = {Wire::reply_lost};
	rig.kiln().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK(rig.kicks(id).at(0).observation == KickObservation::unknown);
	LAPILLI_CHECK(rig.run(id).status == R::running);
	const auto before = rig.kiln().requests;
	rig.pass(3000);
	LAPILLI_CHECK(rig.kiln().requests > before);
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.audit();
}

LAPILLI_TEST("#8 a notice whose receipt was lost is delivered again and applied once") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
	const auto notice = rig.kiln().event(kick, 2);
	//保存した直後に Cc が止まり、受領の応答は届かない
	rig.store.die_after = {rig.store.count + 1};
	LAPILLI_CHECK_THROWS_AS(rig.engine->report_event("kiln", notice), Crash);
	rig.boot();
	const auto again = rig.engine->report_event("kiln", notice);
	LAPILLI_CHECK(again.has_value());
	LAPILLI_CHECK(again->receipt == Receipt::duplicate || again->receipt == Receipt::stale);
	rig.settle(id);
	(void)rig.engine->report_event("kiln", notice);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK_EQ(rig.atlas().called.size(), std::size_t{1});
	rig.audit();
}

LAPILLI_TEST("#16 an unknown result never moves the run on") {
	Rig rig;
	rig.kiln().wires = {Wire::broken};	//提供者の口が例外を投げても、届いたか分からないだけ
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.kiln().online = false;
	for (int i = 0; i < 20; ++i) {
		rig.pass(20000);
		LAPILLI_CHECK_EQ(rig.run(id).state, std::string("place"));
		LAPILLI_CHECK(!is_terminal(rig.run(id).status));
	}
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	LAPILLI_CHECK(rig.atlas().called.empty() && rig.kiln().called.size() == 1);
	rig.audit();
}

LAPILLI_TEST("#25 two ends for one kick move the run once; an old attempt moves nothing") {
	Rig rig(with_sign_off());
	rig.kiln().behave = [&](const ExecuteRequest& r) {
		return r.target.attempt == 1 ? std::optional(rig.kiln().bad(r, "shelf-busy", true)) : std::nullopt;
	};
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	const auto first = rig.kicks(id).at(0).id;
	rig.allow(id);
	rig.pass(3000);
	const auto second = active(rig, id);
	LAPILLI_CHECK(second != first);
	(void)rig.engine->report_event("kiln", rig.kiln().event(first, 2));	//前の試行の終わりが遅れて届く
	rig.drive();
	LAPILLI_CHECK_EQ(active(rig, id), second);
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("place"));
	rig.kiln().finish(second, rig.placed(rig.kiln().rows.at(second).request));
	(void)rig.engine->report_event("kiln", rig.kiln().event(second, 2));
	(void)rig.engine->report_event("kiln", rig.kiln().event(second, 2));
	rig.pass(6000);
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("sign"));
	LAPILLI_CHECK_EQ(rig.atlas().called.size(), std::size_t{1});
	//同じ kick の 2 つ目の、違う終わり: 最初の終端を保ち、後続を止める
	auto other = rig.kiln().event(second, 2);
	other.event_id = "ev-other";
	other.snapshot.status = ExecStatus::failed;
	other.snapshot.effect = Effect::none;
	other.snapshot.seq = 3;
	other.result = rig.kiln().bad(rig.kiln().rows.at(second).request, "bad-lot");
	(void)rig.engine->report_event("kiln", other);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	const auto kicks = rig.kicks(id);
	LAPILLI_CHECK(std::ranges::find(kicks, second, &Kick::id)->result->status == ExecStatus::succeeded);
	rig.audit();
}

LAPILLI_TEST("#27 a restart keeps the state and still takes the result of the open kick") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	const auto step = rig.run(id).step.id;
	rig.boot(false);
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
	LAPILLI_CHECK(rig.run(id).step.id == step && active(rig, id) == kick);
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.audit();
}

//--- 取消

LAPILLI_TEST("#38 a stop that takes hold before the effect is cancelled, not failed") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	(void)rig.engine->cancel(id, kNagi, "stop");
	rig.drive();
	LAPILLI_CHECK(rig.run(id).status == R::cancelling);
	rig.kiln().finish(kick, rig.kiln().stopped(kick));
	rig.pass(10000);
	LAPILLI_CHECK(rig.run(id).status == R::cancelled);
	const auto result = *rig.kicks(id).at(0).result;
	LAPILLI_CHECK(!result.error && result.cancel_id == rig.run(id).cancel->id);
	LAPILLI_CHECK_EQ(rig.count(id, "result.failed") + rig.count(id, "run.failed") + rig.count(id, "step.retried"), std::int64_t{0});
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.audit();
}

LAPILLI_TEST("#39 a stop that is refused or gets no answer does not fail the work") {
	for (const bool refused : {true, false}) {
		Rig rig;
		const auto id = moving(rig);
		const auto kick = active(rig, id);
		if (!refused) rig.kiln().cancel_wires = {Wire::request_lost, Wire::reply_lost};
		else rig.kiln().rows.at(kick).cancel_id = "someone-else";	//同じ実行への別の取消として断られる
		(void)rig.engine->cancel(id, kNagi, "stop");
		for (int i = 0; i < 3; ++i) rig.pass(3000);
		LAPILLI_CHECK(rig.run(id).status == R::cancelling);
		LAPILLI_CHECK(rig.run(id).cancel.has_value());
		LAPILLI_CHECK_EQ(rig.count(id, "result.failed") + rig.count(id, "run.failed"), std::int64_t{0});
		for (const auto& c : rig.kiln().cancels) LAPILLI_CHECK_EQ(c.cancel_id, rig.kiln().cancels[0].cancel_id);
		rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
		rig.pass(10000);
		LAPILLI_CHECK(rig.run(id).status == R::cancelled);
		LAPILLI_CHECK(rig.kicks(id).at(0).result->status == ExecStatus::succeeded);
		LAPILLI_CHECK(rig.atlas().called.empty());
		rig.audit();
	}
}

LAPILLI_TEST("#40 #41 while stopping, a failure stays a failure and a commit stays a commit") {
	for (const bool fails : {true, false}) {
		Rig rig;
		const auto id = moving(rig);
		const auto kick = active(rig, id);
		(void)rig.engine->cancel(id, kNagi, "stop");
		rig.drive();
		const auto request = rig.kiln().rows.at(kick).request;
		rig.kiln().finish(kick, fails ? rig.kiln().bad(request, "shelf-busy", true) : rig.placed(request));
		for (int i = 0; i < 5; ++i) rig.pass(10000);
		LAPILLI_CHECK(rig.run(id).status == (fails ? R::failed : R::cancelled));
		LAPILLI_CHECK(rig.run(id).cancel.has_value());
		const auto kept = *rig.kicks(id).at(0).result;
		if (fails) LAPILLI_CHECK_EQ(kept.error->kind, std::string("shelf-busy"));
		else LAPILLI_CHECK(kept.effect == Effect::committed);
		LAPILLI_CHECK(rig.kiln().called.size() == 1 && rig.atlas().called.empty());
		rig.audit();
	}
}

LAPILLI_TEST("#41 a stop that comes too late for the last step completes the run") {
	Rig rig;
	rig.atlas().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	const auto look = active(rig, id);
	(void)rig.engine->cancel(id, kNagi, "stop");
	rig.drive();
	rig.atlas().finish(look, rig.seen("atlas", rig.atlas().rows.at(look).request));
	rig.pass(10000);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK(rig.run(id).cancel.has_value());
	rig.audit();
}

LAPILLI_TEST("#42 only the provider can say timed out; our own waiting limit is unknown") {
	{
		Rig rig;
		const auto id = moving(rig);
		const auto kick = active(rig, id);
		rig.kiln().finish(kick, rig.kiln().make(rig.kiln().rows.at(kick).request, ExecStatus::timed_out));
		rig.pass(10000);
		LAPILLI_CHECK(rig.run(id).status == R::timed_out);
		rig.audit();
	}
	Rig rig;
	const auto id = moving(rig);
	for (int i = 0; i < 20; ++i) rig.pass(20000);	//処理の期限を大きく過ぎても、動いているとしか答えない
	LAPILLI_CHECK(rig.kicks(id).at(0).observation == KickObservation::unknown);
	LAPILLI_CHECK(!is_terminal(rig.run(id).status));
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.audit();
}

LAPILLI_TEST("#43 #54 a stop follows a moving execution with one id, and never outlives its validity") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	rig.kiln().progress(kick);
	rig.kiln().progress(kick);
	(void)rig.engine->cancel(id, kNagi, "stop");
	rig.drive();
	const auto& tries = rig.kiln().cancels;
	LAPILLI_CHECK(!tries.empty() && !rig.kiln().rows.at(kick).cancel_id.empty());	//人が操作し直さずに受け付けられた
	for (const auto& c : tries) LAPILLI_CHECK(c.cancel_id == tries[0].cancel_id && c.valid_until == tries[0].valid_until && c.reason == tries[0].reason);
	//受け付けた後に Cc が止まっても、新しい仕事は出ない
	rig.boot();
	for (int i = 0; i < 3; ++i) rig.pass(3000);
	LAPILLI_CHECK(rig.run(id).status == R::cancelling);
	LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
	rig.audit();

	//期限を過ぎた取消は出し直さない
	Policy brief;
	brief.cancel_valid_ms = 4000;
	Rig late(input("flow-shelve"), brief);
	const auto other = moving(late);
	late.kiln().cancel_wires = std::deque<Wire>(20, Wire::request_lost);
	(void)late.engine->cancel(other, kNagi, "stop");
	late.drive();
	const auto until = late.run(other).cancel->valid_until;
	late.clock = until + 1;
	const auto before = late.kiln().cancels.size();
	for (int i = 0; i < 4; ++i) late.pass(2000);
	LAPILLI_CHECK_EQ(late.kiln().cancels.size(), before);
	LAPILLI_CHECK(late.run(other).cancel.has_value() && !is_terminal(late.run(other).status));
	late.audit();
}

LAPILLI_TEST("a stop that lands while the Execute is on the wire is not lost") {
	Rig rig;
	const auto plain = rig.kiln().watch;
	std::string id;
	rig.kiln().watch = [&](const ExecuteRequest& r, const CallAuth& a) {
		plain(r, a);
		LAPILLI_CHECK(rig.engine->cancel(id, kNagi, "stop").has_value());
	};
	id = rig.begin_run();
	rig.allow(id);
	for (int i = 0; i < 3; ++i) rig.pass(6000);
	LAPILLI_CHECK(rig.run(id).status == R::cancelled);
	LAPILLI_CHECK(rig.kicks(id).at(0).result->effect == Effect::committed);
	LAPILLI_CHECK(rig.atlas().called.empty());
	rig.audit();
}

//--- 知らせの順序

LAPILLI_TEST("#44 a late end of an old visit does not drive the same state entered again") {
	Rig rig(with_second_try());
	int looks = 0;
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(++looks == 1 ? rig.atlas().good(r, "missing", Json::object()) : rig.seen("atlas", r)); };
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	const auto first = rig.kicks(id).at(0);
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("place"));
	LAPILLI_CHECK(rig.run(id).step.id != first.step && rig.run(id).step.idem != first.idem);
	rig.kiln().behave = nullptr;
	rig.allow(id);
	rig.drive();
	const auto second = active(rig, id);
	(void)rig.engine->report_event("kiln", rig.kiln().event(first.id, 2));
	(void)rig.engine->report_event("kiln", rig.kiln().event(first.id, 1));
	rig.pass(6000);
	LAPILLI_CHECK_EQ(active(rig, id), second);
	LAPILLI_CHECK_EQ(rig.atlas().called.size(), std::size_t{1});
	rig.kiln().finish(second, rig.placed(rig.kiln().rows.at(second).request));
	rig.pass(6000);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	rig.audit();
}

LAPILLI_TEST("#45 a missing notice is recovered by asking, and its late arrival changes nothing") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	rig.kiln().progress(kick);
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));	//知らせは届かない
	rig.pass(10000);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	const auto done = to_json(rig.run(id)).dump();
	for (const std::int64_t seq : {3, 2, 1, 3}) LAPILLI_CHECK(rig.engine->report_event("kiln", rig.kiln().event(kick, seq)).has_value());
	rig.drive();
	LAPILLI_CHECK_EQ(to_json(rig.run(id)).dump(), done);
	LAPILLI_CHECK_EQ(rig.count(id, "run.completed"), std::int64_t{1});
	LAPILLI_CHECK_EQ(rig.count(id, "call"), rig.kiln().requests + rig.atlas().requests);	//全部の呼び出しを 1 度ずつ
	rig.audit();
}

LAPILLI_TEST("#54 the end first, then an older notice: through the end, stale, nothing goes back") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	rig.kiln().progress(kick);
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
	const auto end = rig.engine->report_event("kiln", rig.kiln().event(kick, 3));
	LAPILLI_CHECK(end && end->receipt == Receipt::stored && end->through_seq == 3);
	const auto late = rig.engine->report_event("kiln", rig.kiln().event(kick, 2));
	LAPILLI_CHECK(late && late->receipt == Receipt::stale && late->through_seq == 3);
	rig.drive();
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK(rig.kicks(id).at(0).snapshot->seq == 3);
	rig.audit();
}

LAPILLI_TEST("a gap in the notices is buffered and filled by asking") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	rig.kiln().progress(kick);
	rig.kiln().progress(kick);
	const auto ahead = rig.engine->report_event("kiln", rig.kiln().event(kick, 3));
	LAPILLI_CHECK(ahead && ahead->receipt == Receipt::buffered && ahead->through_seq < 3);
	const auto before = rig.kiln().requests;
	rig.drive();
	LAPILLI_CHECK(rig.kiln().requests > before);
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("place"));
	//出所と内容の取り違え
	auto forged = rig.kiln().event(kick, 3);
	forged.snapshot.effect = Effect::partial;
	LAPILLI_CHECK(rig.engine->report_event("kiln", forged).error() == ErrorCode::event_conflict);
	LAPILLI_CHECK(rig.engine->report_event("atlas", rig.kiln().event(kick, 2)).error() == ErrorCode::origin_rejected);
	auto stranger = rig.kiln().event(kick, 2);
	stranger.target.attempt = 2;
	LAPILLI_CHECK(rig.engine->report_event("kiln", stranger).error() == ErrorCode::origin_rejected);
	rig.audit();
}

//--- 代わりの動き

LAPILLI_TEST("#46 a lost write has no substitute, and a flow cannot ask for one") {
	auto flow = input("flow-shelve");
	flow["states"][0]["fallback"] = {{"maxProbes", 2}, {"backoffMs", 1000}, {"budgetMs", 5000}, {"readSubject", "shelf.mirror.read"}};
	Rig wrong(flow);
	const auto refused = wrong.engine->start(wrong.request());
	LAPILLI_CHECK(!refused.has_value() && !refused.error().errors.empty());

	Rig rig(with_mirror(input("flow-shelve")));
	rig.kiln().wires = {Wire::reply_lost};
	rig.kiln().behave = nullptr;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	rig.kiln().online = false;
	for (int i = 0; i < 20; ++i) rig.pass(20000);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	LAPILLI_CHECK(rig.kiln().called.size() == 1 && rig.sites["mirage"]->called.empty() && rig.atlas().called.empty());
	rig.audit();
}

LAPILLI_TEST("#47 without the ledger nothing is acknowledged or sent, and it goes on after") {
	Rig rig;
	const auto id = rig.begin_run();
	rig.store.outage = true;
	LAPILLI_CHECK_THROWS_AS(rig.allow(id), Outage);
	LAPILLI_CHECK_THROWS_AS(rig.drive(), Outage);
	rig.store.outage = false;
	LAPILLI_CHECK_EQ(rig.cards(id).size(), std::size_t{1});
	rig.kiln().behave = nullptr;
	//送っている間に台帳が落ち、応答を残せない
	const auto plain = rig.kiln().watch;
	rig.kiln().watch = [&](const ExecuteRequest& r, const CallAuth& a) {
		plain(r, a);
		rig.store.outage = true;
	};
	rig.allow(id);
	LAPILLI_CHECK_THROWS_AS(rig.drive(), Outage);
	const auto kick = active(rig, id);
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
	LAPILLI_CHECK_THROWS_AS(rig.engine->report_event("kiln", rig.kiln().event(kick, 2)), Outage);
	LAPILLI_CHECK_THROWS_AS(rig.engine->cancel(id, kNagi, "stop"), Outage);
	LAPILLI_CHECK(!rig.run(id).cancel.has_value());
	LAPILLI_CHECK_EQ(rig.count(id, "event.received"), std::int64_t{0});
	rig.store.outage = false;
	const auto again = rig.engine->report_event("kiln", rig.kiln().event(kick, 2));
	LAPILLI_CHECK(again && again->receipt == Receipt::stored);
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK(rig.kiln().called.size() == 1 && rig.kiln().committed() == 1);
	rig.audit();
}

LAPILLI_TEST("#48 a spent budget holds only its own run; the mirror answers and a contradiction is caught") {
	Rig rig(with_mirror(with_sign_off()));
	const auto stuck = rig.begin_run("k1", "b1");
	rig.allow(stuck);
	rig.atlas().wires = {Wire::reply_lost};
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(rig.atlas().good(r, "seen", {{"commit", kCommit}, {"digest", kDigest}, {"lot", 4}})); };
	rig.drive();
	rig.atlas().online = false;
	const auto first = active(rig, stuck);
	for (int i = 0; i < 8; ++i) rig.pass(4000);
	LAPILLI_CHECK_EQ(rig.sites["mirage"]->called.size(), std::size_t{1});
	LAPILLI_CHECK(rig.sites["mirage"]->called[0].origin.parent == first);	//元の依頼との親子
	LAPILLI_CHECK_EQ(rig.run(stuck).state, std::string("sign"));

	//写しも答えない run だけが止まり、ほかの run は進む
	rig.sites["mirage"]->online = false;
	const auto held = rig.begin_run("k2", "b2");
	rig.allow(held);
	for (int i = 0; i < 12; ++i) rig.pass(4000);
	LAPILLI_CHECK(rig.run(held).status == R::blocked);
	LAPILLI_CHECK(rig.run(stuck).status == R::waiting_person);
	rig.sites["mirage"]->online = true;
	rig.atlas().online = true;
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(rig.seen("atlas", r)); };
	const auto fine = rig.begin_run("k3", "b3");
	rig.settle(fine);
	LAPILLI_CHECK(rig.run(fine).status == R::completed);

	//元の読取の答えが知らせで届き、写しと違う
	(void)rig.engine->report_event("atlas", rig.atlas().event(first, 2));
	rig.drive();
	LAPILLI_CHECK(rig.run(stuck).status == R::blocked);
	rig.audit();
}

//--- 未受付

LAPILLI_TEST("#53 not found counts only after the acceptance window; then one new kick, one effect") {
	Rig rig;
	rig.kiln().wires = {Wire::late};
	const auto id = rig.begin_run();
	rig.allow(id);
	//送った記録の直後に止まる
	rig.store.die_after = {rig.store.count + 2};
	try {
		rig.drive();
	} catch (const Crash&) {
		rig.boot();
	}
	const auto first = rig.kicks(id).at(0);
	LAPILLI_CHECK(first.sent_at.has_value());
	while (rig.clock + 1000 <= first.accept_by) {
		rig.pass(1000);
		LAPILLI_CHECK_EQ(rig.kicks(id).size(), std::size_t{1});
		LAPILLI_CHECK(rig.kicks(id).at(0).observation == KickObservation::unknown);
	}
	rig.clock = first.accept_by + rig.policy.clock_skew_ms;
	rig.drive();
	LAPILLI_CHECK_EQ(rig.kicks(id).size(), std::size_t{1});	//許容差の間はまだ決めない
	rig.pass(6000);
	rig.kiln().deliver_late();	//元の Execute が今ごろ届く
	rig.settle(id);
	const auto kicks = rig.kicks(id);
	LAPILLI_CHECK(kicks.at(0).disposition == KickDisposition::not_accepted);
	LAPILLI_CHECK(kicks.at(1).previous == first.id && kicks.at(1).attempt == 1 && kicks.at(1).idem == first.idem && kicks.at(1).input_hash == first.input_hash);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK_EQ(rig.kiln().committed(), 1);
	LAPILLI_CHECK_EQ(rig.count(id, "result.failed"), std::int64_t{0});
	rig.audit();
}

LAPILLI_TEST("#53 a refusal before acceptance is reissued, but not without end") {
	for (const auto code : {ErrorCode::expired, ErrorCode::approval_required}) {
		Rig rig;
		rig.kiln().refusals = {code};
		const auto id = rig.begin_run();
		rig.settle(id);
		LAPILLI_CHECK(rig.run(id).status == R::completed && rig.kiln().committed() == 1);
		rig.audit();
		Rig endless;
		endless.kiln().refusals = std::deque<ErrorCode>(50, code);
		const auto other = endless.begin_run();
		endless.settle(other, 30);
		LAPILLI_CHECK(endless.run(other).status == R::blocked && endless.kiln().called.size() < 10);
		endless.audit();
	}
}

//--- 停止点の総当たり

namespace {

struct Plan {
	std::string name;
	std::function<void(Rig&)> prepare;
	//提供者と人の側で毎回起きること。Cc が止まって途中で抜けても、次の回で同じ所から続けられる形にする
	std::function<void(Rig&, const std::string& run, int round)> act;
	std::set<R> ends{R::completed};
};

struct Played {
	std::string id;
	std::int64_t transactions = 0;
	int stops = 0;
};

Played play(Rig& rig, const Plan& plan, bool keep_people) {
	Played out;
	if (plan.prepare) plan.prepare(rig);
	for (int round = 0; round < 80; ++round) {
		try {
			if (out.id.empty()) out.id = rig.start(rig.request()).id;
			rig.tend(out.id);
			if (plan.act) plan.act(rig, out.id, round);
		} catch (const Crash&) {
			++out.stops;
			for (;;) {
				try {
					rig.boot(keep_people);
					break;
				} catch (const Crash&) {
					++out.stops;
				}
			}
		}
		rig.audit();
		if (!out.id.empty() && is_terminal(rig.run(out.id).status)) break;
		rig.clock += 2500;
	}
	out.transactions = rig.store.count;
	return out;
}

//受け付けた依頼を 1 回りごとに進め、知らせを新しい順に届ける。受領が返るまで同じ知らせを出し直す
void work_and_tell(Rig& rig, std::set<std::string>& told, bool stop_when_asked) {
	for (auto& [kick, row] : rig.kiln().rows) {
		if (row.result) continue;
		if (stop_when_asked && !row.cancel_id.empty()) rig.kiln().finish(kick, rig.kiln().stopped(kick));
		else if (row.now().status == ExecStatus::accepted) rig.kiln().progress(kick);
		else if (!stop_when_asked) rig.kiln().finish(kick, rig.placed(row.request));
	}
	for (const auto& [kick, row] : rig.kiln().rows) {
		for (auto seq = static_cast<std::int64_t>(row.trail.size()); seq >= 1; --seq) {
			const auto event = rig.kiln().event(kick, seq);
			if (told.contains(event.event_id)) continue;
			const auto reply = rig.engine->report_event("kiln", event);
			if (!reply) throw lapilli::test::Failure("知らせを受け取らない: " + event.event_id);
			told.insert(event.event_id);
		}
	}
}

std::vector<Plan> plans() {
	std::vector<Plan> out;
	out.push_back({"plain", {}, {}});
	out.push_back({"reply lost", [](Rig& g) { g.kiln().wires = {Wire::reply_lost}; }, {}});
	out.push_back({"request lost", [](Rig& g) { g.kiln().wires = {Wire::request_lost}; }, {}});
	out.push_back({"request late", [](Rig& g) { g.kiln().wires = {Wire::late, Wire::late}; }, [](Rig& g, const auto&, int round) {
		if (round == 3 || round == 20) g.kiln().deliver_late();
	}});
	out.push_back({"client throws", [](Rig& g) { g.kiln().wires = {Wire::broken}; g.atlas().wires = {Wire::broken}; }, {}});
	out.push_back({"read reply lost", [](Rig& g) { g.atlas().wires = {Wire::reply_lost, Wire::request_lost}; }, {}});
	out.push_back({"refused as expired", [](Rig& g) { g.kiln().refusals = {ErrorCode::expired}; }, {}});
	out.push_back({"retry", [](Rig& g) {
		g.kiln().behave = [&g](const ExecuteRequest& r) { return std::optional(r.target.attempt == 1 ? g.kiln().bad(r, "shelf-busy", true) : g.placed(r)); };
	}, {}});
	const auto told = std::make_shared<std::set<std::string>>();
	out.push_back({"job with notices", [told](Rig& g) { told->clear(); g.kiln().behave = nullptr; }, [told](Rig& g, const auto&, int) { work_and_tell(g, *told, false); }});
	out.push_back({"stop while running", [told](Rig& g) { told->clear(); g.kiln().behave = nullptr; }, [told](Rig& g, const std::string& id, int round) {
		if (round >= 3 && !g.run(id).cancel) (void)g.engine->cancel(id, kNagi, "stop");
		work_and_tell(g, *told, true);
	}, {R::cancelled}});
	out.push_back({"stop before sending", {}, [](Rig& g, const std::string& id, int) {
		if (!is_terminal(g.run(id).status) && !g.run(id).cancel) (void)g.engine->cancel(id, kNagi, "stop");
	}, {R::cancelled, R::completed}});
	return out;
}

void sweep(const Plan& plan, const std::string& how, const std::function<void(FaultyStore&)>& arm, bool keep_people, int least_stops = 1) {
	Rig rig;
	arm(rig.store);
	std::ostringstream why;
	why << plan.name << " / " << how << ": ";
	try {
		const auto played = play(rig, plan, keep_people);
		const auto run = rig.run(played.id);
		if (played.stops < least_stops) throw lapilli::test::Failure("止まらなかった");
		const bool one_effect = rig.kiln().committed() == 1;
		const bool ended = plan.ends.contains(run.status) && (run.status == R::cancelled || one_effect);
		const bool waits = (run.status == R::waiting_person || run.status == R::blocked) && !run.reason.empty() && rig.kiln().committed() <= 1;
		if (!ended && !waits) throw lapilli::test::Failure(std::string(name_of(run.status)) + " " + run.reason + ", effects " + std::to_string(rig.kiln().committed()));
		//つながっていて人も応じる筋書きなので、待ちのまま終わるのも見落としとして扱う
		if (!ended) throw lapilli::test::Failure("待ちのまま: " + std::string(name_of(run.status)) + " " + run.reason + " " + run.message);
	} catch (const std::exception& error) {
		throw lapilli::test::Failure(why.str() + error.what());
	}
}

}

LAPILLI_TEST("Cc stopped at every ledger transaction recovers to one effect") {
	std::int64_t tried = 0;
	for (const auto& plan : plans()) {
		std::int64_t first = 0;	//起動の取引の次から
		std::int64_t total = 0;
		{
			Rig rig;
			first = rig.store.count + 1;
			total = play(rig, plan, true).transactions;
		}
		LAPILLI_CHECK(total > first);
		for (std::int64_t n = first; n <= total; ++n) {
			for (const bool keep : {true, false}) {
				sweep(plan, "before " + std::to_string(n), [n](FaultyStore& s) { s.die_before = {n}; }, keep);
				sweep(plan, "after " + std::to_string(n), [n](FaultyStore& s) { s.die_after = {n}; }, keep);
				tried += 2;
			}
		}
	}
	LAPILLI_CHECK(tried > 500);
}

LAPILLI_TEST("Cc stopped again while recovering still ends with one effect") {
	for (const auto& plan : plans()) {
		std::int64_t first = 0;	//起動の取引の次から
		std::int64_t total = 0;
		{
			Rig rig;
			first = rig.store.count + 1;
			total = play(rig, plan, true).transactions;
		}
		for (std::int64_t n = first; n <= total; ++n) {
			for (std::int64_t gap = 1; gap <= 5; ++gap) {
				sweep(plan, "before " + std::to_string(n) + " and +" + std::to_string(gap), [n, gap](FaultyStore& s) { s.die_before = {n, n + gap}; }, false);
			}
		}
	}
}

//--- 実装の後に見つかった食い違い (直したので、戻らないことを見る)

//共通 IF 案 §8.1: ready と同じ artifact の世代・ダイジェスト・seq が一致することを等値照合で確かめる。中継案 #46: 対象版不一致で完了しない
LAPILLI_TEST("a read of another version than the one placed does not complete the run") {
	Rig rig;
	rig.atlas().behave = [&](const ExecuteRequest& r) {
		return std::optional(rig.atlas().good(r, "seen", {{"commit", std::string(40, 'b')}, {"digest", std::string(64, 'e')}, {"lot", 1}}));
	};
	const auto id = rig.begin_run();
	rig.settle(id, 10);
	LAPILLI_CHECK(rig.run(id).status != R::completed);
}
//共通 IF 案 §7.3 の 2: 後から異なる終端を受けたら競合を監査して後続の未実行処理を止める。未受付確定の後に実行の記録が届くのも同じ
LAPILLI_TEST("the end of a kick judged not accepted is a conflict") {
	Rig rig;
	rig.kiln().behave = nullptr;
	rig.kiln().wires = {Wire::reply_lost, Wire::request_lost};
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.kiln().blind = true;
	for (int i = 0; i < 40 && rig.kicks(id).size() < 2; ++i) rig.pass(1000);
	const auto first = rig.kicks(id).at(0).id;
	LAPILLI_CHECK(rig.kicks(id).at(0).disposition == KickDisposition::not_accepted);
	rig.kiln().finish(first, rig.placed(rig.kiln().rows.at(first).request));
	(void)rig.engine->report_event("kiln", rig.kiln().event(first, 2));
	LAPILLI_CHECK(rig.count(id, "conflict") > 0);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
}
//中継案 §6.8 の 1: 同じ ID の別内容と競合する終端は隔離して人に渡す
LAPILLI_TEST("a notice and the stored result that contradict each other stop the run") {
	Rig rig;
	const auto id = moving(rig);
	const auto kick = active(rig, id);
	const auto request = rig.kiln().rows.at(kick).request;
	rig.kiln().finish(kick, rig.placed(request));
	auto told = rig.kiln().event(kick, 2);
	told.result = rig.kiln().bad(request, "bad-lot");
	told.snapshot.status = ExecStatus::failed;
	told.snapshot.effect = Effect::none;
	const auto reply = rig.engine->report_event("kiln", told);
	LAPILLI_CHECK(reply && reply->receipt == Receipt::stored);
	rig.drive();
	LAPILLI_CHECK(rig.count(id, "conflict") > 0);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
}
//中継案 §6.10「run の終端」: 結果の矛盾は blocked。人の判断で事実を上書きしない
LAPILLI_TEST("a stop does not close a run whose results contradict each other") {
	Rig rig(with_sign_off());
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	const auto kick = rig.kicks(id).at(0).id;
	auto other = rig.kiln().event(kick, 2);
	other.snapshot.status = ExecStatus::failed;
	other.snapshot.effect = Effect::none;
	other.result = rig.kiln().bad(rig.kiln().rows.at(kick).request, "bad-lot");
	(void)rig.engine->report_event("kiln", other);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	(void)rig.engine->cancel(id, kNagi, "stop");
	rig.pass(10000);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
}
//共通 IF 案 §7.4 の 5: IDEM_CONFLICT は照合・隔離。提供者に同じ論理効果の別の記録があるので、効果なしとは言えない
LAPILLI_TEST("a stop after an idem conflict stays with a person") {
	Rig rig;
	rig.kiln().refusals = {ErrorCode::idem_conflict};
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	(void)rig.engine->cancel(id, kNagi, "stop");
	rig.pass(10000);
	LAPILLI_CHECK(!is_terminal(rig.run(id).status));
}
//中継案 #48・§6.11: 復帰時に主経路と代替経路の食い違いを検出する (知らせが来なくても)
LAPILLI_TEST("when the main reader comes back, its different answer stops the run") {
	Rig rig(with_mirror(with_sign_off()));
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.atlas().wires = {Wire::reply_lost};
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(rig.atlas().good(r, "seen", {{"commit", kCommit}, {"digest", kDigest}, {"lot", 4}})); };
	rig.drive();
	rig.atlas().online = false;
	for (int i = 0; i < 8; ++i) rig.pass(4000);
	LAPILLI_CHECK_EQ(rig.run(id).state, std::string("sign"));
	rig.atlas().online = true;
	for (int i = 0; i < 20; ++i) rig.pass(30000);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
}
//中継案 §6.10 の 4・§6.11: 長期の未確認は、上限で blocked に移して人に引き継ぐ (取消中なら意図を持ったまま)
LAPILLI_TEST("an execution that never ends is handed to a person") {
	for (const bool stopping : {false, true}) {
		Rig rig;
		const auto id = moving(rig);
		if (stopping) (void)rig.engine->cancel(id, kNagi, "stop");
		for (int i = 0; i < 200; ++i) rig.pass(20000);	//処理の期限 20 秒に対して 1 時間余り
		LAPILLI_CHECK(rig.run(id).cancel.has_value() == stopping);
		LAPILLI_CHECK(rig.run(id).status == R::blocked);
	}
}
//中継案 §13 U15 (spec §2 の U15): 後継 run は、前の run が確定した登録を出し直さず読取で確かめる
LAPILLI_TEST("after a new catalog revision the successor does not place the same bundle again") {
	Rig rig;
	auto request = rig.request();
	request.basis = TaskBasis{"guild", "garden", "task-9", "rev-a", "束を棚に置く", {}, {}, false};
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(rig.atlas().good(r, "missing", Json::object())); };
	const auto first = rig.start(request);
	rig.settle(first.id);
	LAPILLI_CHECK(rig.run(first.id).status == R::failed && rig.kiln().committed() == 1);
	rig.atlas().behave = [&](const ExecuteRequest& r) { return std::optional(rig.seen("atlas", r)); };
	auto catalog = input("catalog-kiln");
	catalog["revision"] = 5;
	catalog["summary"] = "説明だけを直した";
	rig.kiln().replace_catalog(catalog);
	LAPILLI_CHECK(!rig.services->refresh("kiln", {"guild", "garden", "c", "d", std::nullopt}));
	request.start_key = "k2";
	const auto second = rig.start(request);
	rig.settle(second.id);
	LAPILLI_CHECK_EQ(rig.kiln().committed(), 1);
}
