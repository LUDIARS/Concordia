// Domain: ana-engine
// 受入 (QA): 承認と取消の順・対象の版の変化・画面と権限・縦断ケース 2・3 (acceptance_decision の続き)
#include "ana/acceptance/decision_kit.hpp"

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using C = DecisionChoice;
using A = AnswerOutcome;
using R = RunStatus;

LAPILLI_TEST("#50 approve and stop in every order keep the intent to stop") {
	//許可 → 取消
	{
		Rig rig;
		const auto id = rig.begin_run();
		const auto d = rig.card(id);
		rig.answer(d, C::allow);
		LAPILLI_CHECK(rig.answer(d, C::request_cancel) == A::cancelling);
		rig.settle(id);
		LAPILLI_CHECK(rig.run(id).cancel.has_value() && rig.run(id).status == R::cancelled);
		LAPILLI_CHECK(rig.kiln().called.empty());
		const auto kick = rig.kicks(id).at(0);
		LAPILLI_CHECK(kick.disposition == KickDisposition::withdrawn_before_send);
		LAPILLI_CHECK(rig.read([&](LedgerTx& tx) { return ledger::approval(tx, kick.approval); })->state == Approval::State::unused);
		rig.audit();
	}
	//取消 → 許可
	{
		Rig rig;
		const auto id = rig.begin_run();
		const auto d = rig.card(id);
		LAPILLI_CHECK(rig.answer(d, C::request_cancel) == A::cancelling);
		const auto late = rig.answer(d, C::allow);
		LAPILLI_CHECK(late != A::allowed && late != A::replayed);
		rig.settle(id);
		LAPILLI_CHECK(rig.run(id).cancel.has_value() && rig.run(id).status == R::cancelled);
		LAPILLI_CHECK(rig.kiln().called.empty() && rig.kicks(id).empty());
		rig.audit();
	}
	//許可 → 送信済み → 取消
	{
		Rig rig;
		rig.kiln().behave = nullptr;
		const auto id = rig.begin_run();
		const auto d = rig.card(id);
		rig.answer(d, C::allow);
		rig.drive();
		LAPILLI_CHECK(rig.answer(d, C::request_cancel) == A::cancelling);
		rig.drive();
		LAPILLI_CHECK_EQ(rig.kiln().cancels.size(), std::size_t{1});
		LAPILLI_CHECK(rig.run(id).status == R::cancelling);
		const auto kick = rig.kicks(id).at(0).id;
		rig.kiln().finish(kick, rig.kiln().stopped(kick));
		rig.pass(10000);
		LAPILLI_CHECK(rig.run(id).status == R::cancelled);
		LAPILLI_CHECK_EQ(rig.kiln().called.size(), std::size_t{1});
		rig.audit();
	}
}

LAPILLI_TEST("#51 a changed target or rule replaces the card; the old button makes no kick") {
	for (const bool rule : {true, false}) {
		Rig rig;
		auto request = rig.request();
		request.basis = task();
		const auto run = rig.start(request);
		const auto old = rig.card(run.id);
		if (rule) {
			rig.policy.rev = "2";
			rig.boot();
		} else {
			rig.engine->rebase(run.work, task("rev-b"));
		}
		LAPILLI_CHECK(rig.answer(old, C::allow) == A::superseded);
		rig.drive();
		LAPILLI_CHECK(rig.kicks(run.id).empty());
		const auto fresh = rig.card(run.id);
		LAPILLI_CHECK(fresh.id == old.id && fresh.rev == old.rev + 1);
		LAPILLI_CHECK(rig.answer(old, C::allow) == A::superseded);
		LAPILLI_CHECK(rig.answer(old, C::deny) == A::superseded);
		LAPILLI_CHECK(rig.kicks(run.id).empty());
		LAPILLI_CHECK(rig.answer(fresh, C::allow) == A::allowed);
		rig.audit();
	}
}

LAPILLI_TEST("#51 the target changes after the approval but before sending") {
	Rig rig;
	auto request = rig.request();
	request.basis = task();
	const auto run = rig.start(request);
	rig.allow(run.id);
	rig.engine->rebase(run.work, task("rev-b"));
	rig.drive();
	LAPILLI_CHECK(rig.kiln().called.empty());
	LAPILLI_CHECK_EQ(rig.card(run.id).task_revision, std::string("rev-b"));
	rig.audit();
}

LAPILLI_TEST("#52 a notification button alone decides nothing; the signed-in answer does") {
	Rig rig;
	const auto id = rig.begin_run();
	const auto d = rig.card(id);
	for (const auto choice : {C::allow, C::deny, C::request_cancel}) LAPILLI_CHECK(rig.answer(d, choice, {"toki", false}) == A::unverified);
	LAPILLI_CHECK(rig.kicks(id).empty() && rig.cards(id).size() == 1 && !rig.run(id).cancel);
	LAPILLI_CHECK_EQ(rig.count(id, "answer.rejected"), std::int64_t{3});
	rig.roles.erase("toki/keeper/garden");
	LAPILLI_CHECK(rig.answer(d, C::allow, {"toki", false}) == A::unverified);
	LAPILLI_CHECK(rig.answer(d, C::allow) == A::forbidden);
	const auto all = rig.history(id);
	LAPILLI_CHECK_EQ(all.back().kind, std::string("answer.rejected"));
	LAPILLI_CHECK(!all.back().body.at("why").get<std::string>().empty());
	LAPILLI_CHECK(rig.answer(d, C::allow, {"sora", true}) == A::allowed);
	LAPILLI_CHECK_EQ(rig.kicks(id).size(), std::size_t{1});
	rig.audit();
}

LAPILLI_TEST("case 2: the card survives a restart and is consumed once") {
	Rig rig;
	const auto id = rig.begin_run();
	const auto before = rig.card(id);
	rig.boot(false);
	rig.drive();
	const auto after = rig.card(id);
	LAPILLI_CHECK(after.key() == before.key());
	rig.vault.people = {"nagi"};
	LAPILLI_CHECK(rig.answer(before, C::allow) == A::allowed);
	rig.boot();
	LAPILLI_CHECK(rig.answer(before, C::allow) == A::replayed);
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK_EQ(rig.kiln().committed(), 1);
	rig.audit();
}

LAPILLI_TEST("case 3: a reply lost after the effect is found again, not repeated") {
	Rig rig;
	rig.kiln().wires = {Site::Wire::reply_lost};
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK(rig.kicks(id).at(0).observation == KickObservation::unknown);
	LAPILLI_CHECK(rig.atlas().called.empty());
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
	LAPILLI_CHECK(rig.kiln().called.size() == 1 && rig.kiln().committed() == 1);
	rig.audit();
}

//--- 実装の後に見つかった食い違い (直したので、戻らないことを見る)

//中継案 §6.10 C5・共通 IF 案 §7.2: 送信権を取る時点で、取消意図・権限・承認の期限・固定版を再検査する
LAPILLI_TEST("an approver who lost the role before sending is asked again") {
	Rig rig;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.roles.erase("toki/keeper/garden");
	rig.drive();
	LAPILLI_CHECK(rig.kiln().called.empty());
}
LAPILLI_TEST("nothing is sent for a requester who lost the right to operate") {
	Rig rig;
	const auto id = rig.begin_run();
	rig.allow(id);
	rig.roles.erase("nagi/operator/garden");
	rig.drive();
	LAPILLI_CHECK(rig.kiln().called.empty());
}
//共通 IF 案 §7.1: blocked は解決後に running へ戻る。復帰時に最新権限を再評価する
LAPILLI_TEST("a run held for a missing permission goes on once it is granted again") {
	Rig rig;
	const auto id = rig.begin_run();
	rig.services->add({"kiln", rig.sites["kiln"], {}, {"garden"}, true});
	(void)rig.services->refresh("kiln", {"guild", "garden", "c", "d", std::nullopt});
	rig.allow(id);
	rig.drive();
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
	rig.add_service("kiln", {"bundle.shelf.place"});
	LAPILLI_CHECK(rig.engine->recheck(id, kNagi).has_value());
	rig.settle(id);
	LAPILLI_CHECK(rig.run(id).status == R::completed);
}
//共通 IF 案 §2.1 の 4: 完了判定の前にタスク改訂を再確認し、改訂差は blocked。対象版の証跡が揃ったときだけ completed
LAPILLI_TEST("conditions changed after the effect are not completed with the old proof") {
	Rig rig;
	rig.kiln().behave = nullptr;
	auto request = rig.request();
	request.basis = task();
	const auto run = rig.start(request);
	rig.allow(run.id);
	rig.drive();
	auto changed = task("rev-b");
	changed.criteria[0].definition_ref = "def-placed-2";
	rig.engine->rebase(run.work, changed);
	const auto kick = rig.kicks(run.id).at(0).id;
	rig.kiln().finish(kick, rig.placed(rig.kiln().rows.at(kick).request));
	rig.pass(10000);
	LAPILLI_CHECK(rig.run(run.id).status != R::completed);
}
//共通 IF 案 §6.1・§2.1: tenant・project は操作の境界と一致させる
LAPILLI_TEST("a task of another project or tenant is refused as the basis") {
	for (const bool tenant : {true, false}) {
		Rig rig;
		auto request = rig.request();
		request.basis = task();
		(tenant ? request.basis->tenant : request.basis->project) = "elsewhere";
		LAPILLI_CHECK(!rig.engine->start(request).has_value());
	}
}
//共通 IF 案 §2.1 の 4: 事前条件を検査してから始める。確かめる口が無いなら、少なくとも人に見せて止まる
LAPILLI_TEST("preconditions of the task are shown to the person who starts") {
	Rig rig;
	auto request = rig.request();
	request.basis = task();
	request.basis->preconditions = {"先に窯の火を落とす"};
	const auto out = rig.engine->start(request);
	if (!out) return;
	const auto d = rig.card(out->run.id);
	const auto shown = out->run.message + d.reason + d.command;
	LAPILLI_CHECK(shown.find("先に窯の火を落とす") != std::string::npos);
}
//中継案 §6.4・共通 IF 案 §2.1 の 1: 同じ開始要求は同じ run を返す。提供者が今つながるかには依らない
LAPILLI_TEST("the same start returns the same run while a provider is away") {
	Rig rig;
	const auto id = rig.begin_run();
	rig.atlas().online = false;
	rig.boot();
	const auto again = rig.engine->start(rig.request());
	LAPILLI_CHECK(again.has_value() && again->existing && again->run.id == id);
}
