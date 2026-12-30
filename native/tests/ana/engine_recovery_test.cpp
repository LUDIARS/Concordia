// Domain: ana-engine
// 応答の消失・再起動・取消・知らせの逆順。
#include "ana/engine_bench.hpp"

using namespace concordia::ana;
using namespace concordia::ana::test;
using Delivery = SyntheticProvider::Delivery;

LAPILLI_TEST("lost reply is recovered by asking") {
	Bench b;
	b.provider->deliveries = {Delivery::reply_lost};
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	LAPILLI_CHECK(b.kicks(id).at(0).observation == KickObservation::unknown);
	b.advance(1000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
}

LAPILLI_TEST("undelivered request is reissued only after the acceptance window") {
	Bench b;
	b.provider->deliveries = {Delivery::never_arrives};
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	b.advance(1000);
	LAPILLI_CHECK_EQ(b.kicks(id).size(), std::size_t{1});	//期限の前の NOT_FOUND は証拠にならない
	b.advance(31001);
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	const auto kicks = b.kicks(id);
	LAPILLI_CHECK(kicks.at(0).disposition == KickDisposition::not_accepted);
	LAPILLI_CHECK_EQ(kicks.at(1).previous, kicks.at(0).id);
	LAPILLI_CHECK_EQ(kicks.at(1).attempt, std::int64_t{1});
	LAPILLI_CHECK_EQ(kicks.at(1).approval, kicks.at(0).approval);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
	LAPILLI_CHECK_EQ(b.count(id, "decision.opened"), std::size_t{1});
}

LAPILLI_TEST("provider without a durable ledger never proves absence of a write") {
	Bench b;
	b.provider->durable = false;
	b.provider->deliveries = {Delivery::never_arrives};
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	for (int i = 0; i < 12; ++i) b.advance(30000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);
	LAPILLI_CHECK_EQ(b.run(id).reason, std::string("unconfirmed"));
	LAPILLI_CHECK_EQ(b.kicks(id).size(), std::size_t{1});
}

LAPILLI_TEST("restart after approval waits for the same person") {
	Bench b;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.vault.present.clear();	//再起動で本人の委譲は消える
	b.boot();
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::waiting_person);
	LAPILLI_CHECK_EQ(b.run(id).reason, std::string("reauth"));
	LAPILLI_CHECK(b.provider->executes.empty());
	b.roles.insert("ren:operator");
	b.vault.present = {"ren"};
	LAPILLI_CHECK(!b.engine->reauthenticate(id, {"ren", true}));
	b.vault.present = {"mika"};
	LAPILLI_CHECK(b.engine->reauthenticate(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
	LAPILLI_CHECK_EQ(b.count(id, "decision.opened"), std::size_t{1});
}

LAPILLI_TEST("restart in the middle of sending does not send twice") {
	Bench b;
	b.hold_writes = true;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	const auto kick = b.kicks(id).at(0).id;
	b.boot();
	b.provider->complete(kick, b.recorded(b.provider->row(kick).request));
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{2});
}

LAPILLI_TEST("old owner cannot write after a takeover") {
	Bench b;
	const auto id = b.start().id;
	Engine other({*b.store, *b.services, b.vault, [](const auto&, const auto&, const auto&) { return true; }, {}, [&b] { return b.clock; },
		[](std::string_view p) { return std::string(p) + "-x"; }, {}, {}, Policy{.tenant = "t1"}});
	other.begin("other");
	bool stopped = false;
	try {
		b.reply(DecisionChoice::allow);
	} catch (const std::runtime_error&) {
		stopped = true;
	}
	LAPILLI_CHECK(stopped);
	LAPILLI_CHECK(b.kicks(id).empty());
}

LAPILLI_TEST("cancel before send never reaches the provider") {
	Bench b;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	LAPILLI_CHECK(b.engine->cancel(id, {"mika", true}, "changed-mind").has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::cancelled);
	LAPILLI_CHECK(b.kicks(id).at(0).disposition == KickDisposition::withdrawn_before_send);
	LAPILLI_CHECK(b.provider->executes.empty());
	LAPILLI_CHECK_EQ(b.count(id, "run.failed"), std::size_t{0});
}

LAPILLI_TEST("cancel follows a moving execution with the same id") {
	Bench b;
	b.hold_writes = true;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	const auto kick = b.kicks(id).at(0).id;
	b.provider->progress(kick);	//Cc の知らない間に進んだ
	(void)b.engine->cancel(id, {"mika", true}, "changed-mind");
	b.provider->cancel_refusals = {ErrorCode::stale_cancel};
	b.drive();
	LAPILLI_CHECK_EQ(b.provider->cancels.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(b.provider->cancels[0].cancel_id, b.provider->cancels[1].cancel_id);
	LAPILLI_CHECK_EQ(b.provider->cancels[0].valid_until, b.provider->cancels[1].valid_until);
	LAPILLI_CHECK(b.run(id).status == RunStatus::cancelling);	//受付は停止の確認ではない
	b.provider->complete(kick, b.provider->cancelled(kick));
	b.advance(5000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::cancelled);
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{1});
}

LAPILLI_TEST("cancel does not hide a failure or a commit") {
	for (const bool fails : {true, false}) {
		Bench b;
		b.hold_writes = true;
		const auto id = b.start().id;
		b.reply(DecisionChoice::allow);
		b.drive();
		const auto kick = b.kicks(id).at(0).id;
		(void)b.engine->cancel(id, {"mika", true}, "changed-mind");
		b.drive();
		const auto& request = b.provider->row(kick).request;
		b.provider->complete(kick, fails ? b.provider->failed(request, "store-busy", true) : b.recorded(request));
		b.advance(5000);
		//失敗は失敗のまま。登録が済んだ場合は残り (読み返し) だけを止める
		LAPILLI_CHECK(b.run(id).status == (fails ? RunStatus::failed : RunStatus::cancelled));
		LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{1});
		LAPILLI_CHECK_EQ(b.count(id, "result.succeeded"), std::size_t{fails ? 0U : 1U});
	}
}

LAPILLI_TEST("events in reverse order move the run once") {
	Bench b;
	b.hold_writes = true;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	const auto kick = b.kicks(id).at(0).id;
	b.provider->progress(kick);
	const auto running = b.provider->event(kick, "e2");
	b.provider->complete(kick, b.recorded(b.provider->row(kick).request));
	const auto terminal = b.provider->event(kick, "e3");
	const auto first = b.engine->report_event("conflux", terminal);
	LAPILLI_CHECK(first && first->receipt == Receipt::stored && first->through_seq == 3);
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	const auto late = b.engine->report_event("conflux", running);
	LAPILLI_CHECK(late && late->receipt == Receipt::stale && late->through_seq == 3);
	const auto again = b.engine->report_event("conflux", terminal);
	LAPILLI_CHECK(again && again->receipt == Receipt::duplicate);
	auto forged = terminal;
	forged.snapshot.observed_at += 1;
	LAPILLI_CHECK(b.engine->report_event("conflux", forged).error() == ErrorCode::event_conflict);
	LAPILLI_CHECK(b.engine->report_event("revisor", terminal).error() == ErrorCode::origin_rejected);
	LAPILLI_CHECK_EQ(b.count(id, "run.completed"), std::size_t{1});
}

LAPILLI_TEST("looking has a budget and a person can ask again") {
	Bench b;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	const auto normal = b.provider->answer;
	b.provider->answer = [&](const ExecuteRequest& r) {
		if (r.target.pin.subject == "build.record.read") b.provider->online = false;
		return normal(r);
	};
	b.provider->deliveries = {Delivery::normal, Delivery::reply_lost};
	b.drive();
	for (int i = 0; i < 6; ++i) b.advance(4000);
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);
	LAPILLI_CHECK_EQ(b.run(id).reason, std::string("unconfirmed"));
	b.provider->online = true;
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);
	LAPILLI_CHECK(b.engine->recheck(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
}

LAPILLI_TEST("a conflict clears only when the provider confirms the first result") {
	Bench b;
	b.hold_writes = true;
	const auto id = b.start().id;
	b.reply(DecisionChoice::allow);
	b.drive();
	const auto kick = b.kicks(id).at(0).id;
	const auto& request = b.provider->row(kick).request;
	b.provider->complete(kick, b.recorded(request));
	const auto truth = b.provider->row(kick);
	auto told = b.provider->event(kick, "e2");
	told.result = b.provider->failed(request, "store-busy", true);
	told.snapshot.status = ExecStatus::failed;
	told.snapshot.effect = Effect::none;
	LAPILLI_CHECK(b.engine->report_event("conflux", told).has_value());
	b.drive();
	LAPILLI_CHECK_EQ(b.run(id).reason, std::string("conflict"));
	LAPILLI_CHECK_EQ(b.provider->executes.size(), std::size_t{1});

	//提供者が別の結果を言う間は、確かめ直しても解けない
	b.provider->row(kick).result = told.result;
	LAPILLI_CHECK(b.engine->recheck(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::blocked);
	b.provider->row(kick) = truth;
	LAPILLI_CHECK(b.engine->recheck(id, {"mika", true}).has_value());
	b.drive();
	LAPILLI_CHECK(b.run(id).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.provider->books().effects, std::int64_t{1});
}
