// Domain: ana-engine
// 受入 (QA): 途絶・照会・取消。中継案 §12 の #7 #8 #16 #25 #27 #38〜41、縦断ケース 3・4。続きは acceptance_cancel・acceptance_sweep・acceptance_contradiction
#include "ana/acceptance/recovery_kit.hpp"

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using R = RunStatus;
using Wire = Site::Wire;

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
