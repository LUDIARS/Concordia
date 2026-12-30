// Domain: ana-engine
// 受入 (QA): 取消の境目・遅れた知らせ・台帳の途絶・予算・再発行。中継案 §12 の #42〜48 #53 #54
#include "ana/acceptance/recovery_kit.hpp"

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using R = RunStatus;
using Wire = Site::Wire;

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
