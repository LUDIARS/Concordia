// Domain: ana-engine
// 受入 (QA): 食い違う結果・対象の版の不一致・終わらない実行・後継の run
#include "ana/acceptance/recovery_kit.hpp"

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using R = RunStatus;
using Wire = Site::Wire;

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
