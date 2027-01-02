// Domain: session-runs
// クラウドのセッションで 1 回だけ動かす台帳 (spec/feature/session-runs.md) を、偽の起動役・起動口・ランナーで口から通して確かめる。
// 番号 T1・T2・T3・T5・T9・T11 は仕様書の第 12 章。DB を戻す T4 は session_runs_restore_test。
#include "session_runs/answers.hpp"
#include "session_runs_support.hpp"

#include <functional>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace {

//要求を出して、発行された予約を 1 件返す
Json reserve(RunWorld& w, const std::string& key, const Json& more = Json::object()) {
	const auto made = w.submit(w.order(key, more));
	if (made.status != 200 || made.body.at("run").at("state") != "reserved") throw lapilli::test::Failure(made.body.dump());
	for (const auto& row : w.reserved(more.value("target", std::string("claude-a")) == "claude-b" ? "site-b" : "site-a")) {
		if (row.at("requestHash") == made.body.at("run").at("requestHash")) return merged(row, Json{{"requestId", made.body.at("run").at("requestId")}});
	}
	throw lapilli::test::Failure("no reservation");
}
std::string id_of(const Json& reservation) { return reservation.at("requestId").get<std::string>(); }

//起動まで済ませたランナー
FakeRunner launched(RunWorld& w, FakeProvider& provider, const Json& reservation) {
	FakeLauncher launcher{w, provider};
	LAPILLI_CHECK_EQ(launcher.launch(FakeLauncher::ask_of(reservation)), std::string());
	return FakeRunner{w, reservation.at("attemptId").get<std::string>()};
}

std::string denied(RunWorld& w, const Json& order) {
	const auto answer = w.submit(order);
	LAPILLI_CHECK_EQ(answer.status, 200);
	LAPILLI_CHECK_EQ(answer.body.at("run").at("state").get<std::string>(), std::string("denied"));
	LAPILLI_CHECK_EQ(answer.body.at("run").at("key").get<std::string>(), std::string("revoked"));
	return answer.body.at("run").at("reason").get<std::string>();
}

} // namespace

LAPILLI_TEST("登録した範囲の依頼は、人の操作なしで 1 回だけ動き、結果が依頼元に返る") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto made = w.submit(w.order("shot-1"));
	LAPILLI_CHECK_EQ(made.body.at("run").at("state").get<std::string>(), std::string("reserved"));
	LAPILLI_CHECK(!made.body.dump().contains("attemptId"));
	FakeLauncher{w, provider}.tick();
	LAPILLI_CHECK_EQ(provider.calls, 1);
	FakeRunner runner{w, provider.sessions.at(0)};
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.work.at("operation").get<std::string>(), std::string("capture"));
	LAPILLI_CHECK_EQ(runner.work.at("input").at("date").get<std::string>(), std::string("shot-1"));
	const auto id = made.body.at("run").at("requestId").get<std::string>();
	LAPILLI_CHECK_EQ(w.state(id), std::string("claimed"));
	LAPILLI_CHECK(runner.report().body.at("accepted").get<bool>());
	LAPILLI_CHECK_EQ(w.state(id), std::string("running"));
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	const auto run = w.run(id);
	LAPILLI_CHECK_EQ(run.at("state").get<std::string>(), std::string("succeeded"));
	LAPILLI_CHECK_EQ(run.at("key").get<std::string>(), std::string("closed"));
	LAPILLI_CHECK_EQ(run.at("cleanup").at("remaining").get<int>(), 0);
	//実行の終わりを、検収の合格と見せない
	LAPILLI_CHECK_EQ(run.at("acceptance").get<std::string>(), std::string("not_checked"));
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
}

LAPILLI_TEST("T1 起動の応答を失い、同じキーで 3 回出しても、起動口は 1 回") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	provider.sessions_per_call = 2;	//提供元が 2 つ作ったとしても
	FakeLauncher launcher{w, provider};
	launcher.lose_response = true;
	const auto order = w.order("shot-1");
	std::string id;
	for (int i = 0; i < 3; ++i) {
		const auto answer = w.submit(order);
		LAPILLI_CHECK_EQ(answer.status, 200);
		LAPILLI_CHECK_EQ(answer.body.at("duplicate").get<bool>(), i > 0);
		if (i == 0) id = answer.body.at("run").at("requestId").get<std::string>();
		LAPILLI_CHECK_EQ(answer.body.at("run").at("requestId").get<std::string>(), id);
		launcher.tick();
	}
	LAPILLI_CHECK_EQ(provider.calls, 1);
	for (const auto& attempt : provider.sessions) (void)FakeRunner{w, attempt}.claim();
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
	//許可の応答そのものを失った起動役が聞き直しても、もう一度は許さない
	RunWorld other;
	other.ready();
	const auto row = reserve(other, "shot-1");
	LAPILLI_CHECK(other.site("site-a", "POST", "/launch", FakeLauncher::ask_of(row)).body.at("granted").get<bool>());
	FakeProvider unused;
	FakeLauncher again{other, unused};
	LAPILLI_CHECK_EQ(again.launch(FakeLauncher::ask_of(row)), std::string("already_launched"));
	LAPILLI_CHECK_EQ(unused.calls, 0);
	//起動されなかったので、期限で expired になり、待ちには戻らない
	other.net.now += 15 * kRunMinute;
	LAPILLI_CHECK_EQ(other.state(id_of(row)), std::string("expired"));
	LAPILLI_CHECK(other.reserved().empty());
}

LAPILLI_TEST("T1 起動口の返事は証拠として残し、後の照会で決まった答えに替えられる") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	const auto attempt = row.at("attemptId");
	const auto receipt = [&](const Json& more) { return w.site("site-a", "POST", "/receipt", merged(Json{{"schemaVersion", 1}, {"attemptId", attempt}}, more)).body; };
	LAPILLI_CHECK_EQ(receipt(Json{{"result", "unknown"}}).at("reason").get<std::string>(), std::string("not_launched"));
	FakeLauncher launcher{w, provider};
	launcher.lose_response = true;
	LAPILLI_CHECK_EQ(launcher.launch(FakeLauncher::ask_of(row)), std::string());
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("receipt").at("result").get<std::string>(), std::string("unknown"));
	LAPILLI_CHECK(receipt(Json{{"result", "accepted"}, {"remoteId", "remote-9"}}).at("recorded").get<bool>());
	LAPILLI_CHECK(receipt(Json{{"result", "accepted"}, {"remoteId", "remote-9"}}).at("recorded").get<bool>());
	LAPILLI_CHECK_EQ(receipt(Json{{"result", "accepted"}, {"remoteId", "remote-8"}}).at("reason").get<std::string>(), std::string("already_finished"));
	//受付は、実行の許可でも開始でもない
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("launching"));
}

LAPILLI_TEST("T2 2 つのセッションが同時に claim しても、許可は 1 つ") {
	RunWorld w;
	w.ready(workflow_form(Json{{"limits", Json{{"maxConcurrent", 20}, {"maxPerDay", 100}, {"maxConsecutiveFailures", 5}}}}));
	FakeProvider provider;
	for (int round = 0; round < 15; ++round) {
		const auto row = reserve(w, "shot-" + std::to_string(round));
		auto first = launched(w, provider, row);
		FakeRunner second{w, first.attempt_id};
		std::string a;
		std::string b;
		std::atomic<int> gate = 0;
		const auto race = [&gate](FakeRunner& runner, std::string& out) {
			++gate;
			while (gate < 2) std::this_thread::yield();
			out = runner.claim();
		};
		std::thread left(race, std::ref(first), std::ref(a));
		std::thread right(race, std::ref(second), std::ref(b));
		left.join();
		right.join();
		LAPILLI_CHECK((a.empty() && b == "already_claimed") || (b.empty() && a == "already_claimed"));
		LAPILLI_CHECK_EQ(w.starts.load(), round + 1);
		LAPILLI_CHECK_EQ((a.empty() ? first : second).finish_status(), std::string("accepted"));
	}
}

LAPILLI_TEST("T3 claim の返事を失って送り直すと、同じ許可が返る") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	auto runner = launched(w, provider, reserve(w, "shot-1"));
	const auto first = runner.send_claim(runner.claim_body());
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.key, first.body.at("key").get<std::string>());
	LAPILLI_CHECK(same(runner.send_claim(runner.claim_body()).body, first.body, "repeated claim"));
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
	//Cc の秘密が変わると、同じ鍵は作れない。別の鍵を出さずに断る
	w.close();
	w.secret = "another-test-only-secret-0123456789abcdef";
	w.open();
	LAPILLI_CHECK_EQ(runner.claim(), std::string("key_unavailable"));
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));	//持っている鍵は、そのまま使える
}

LAPILLI_TEST("T5 期限の後の結果は、持ち主の物だけ受ける") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto holder = launched(w, provider, row);
	LAPILLI_CHECK_EQ(holder.claim(), std::string());
	w.net.now += 5 * kRunMinute;
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("unknown"));
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("reason").get<std::string>(), std::string("lease_lost"));
	LAPILLI_CHECK(w.reserved().empty());	//待ちへ戻さない
	LAPILLI_CHECK_EQ(holder.claim(), std::string("lease_lost"));
	//別の要求の鍵・作った鍵では、状態は変わらない
	auto other = launched(w, provider, reserve(w, "shot-2"));
	LAPILLI_CHECK_EQ(other.claim(), std::string());
	FakeRunner stranger{w, holder.attempt_id};
	stranger.key = other.key;
	LAPILLI_CHECK_EQ(stranger.finish_status(), std::string("unauthorized"));
	stranger.key = std::string(43, 'A');
	LAPILLI_CHECK_EQ(stranger.finish_status(), std::string("unauthorized"));
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("unknown"));
	//鍵の期限も過ぎた後でも、持ち主なら受ける
	w.net.now += 60 * kRunMinute;
	LAPILLI_CHECK_EQ(holder.finish_status(), std::string("accepted"));
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("succeeded"));
	LAPILLI_CHECK_EQ(holder.finish_status(), std::string("duplicate"));
	const auto changed = holder.finish(Json{{"outcome", "failed"}});
	LAPILLI_CHECK_EQ(changed.body.at("status").get<std::string>(), std::string("rejected"));
	LAPILLI_CHECK_EQ(changed.body.at("reason").get<std::string>(), std::string("already_finished"));
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("succeeded"));
}

LAPILLI_TEST("見失っていた持ち主が戻れば続けられ、人が結論を書いた後は受けない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	w.net.now += 6 * kRunMinute;
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("unknown"));
	LAPILLI_CHECK(runner.report().body.at("accepted").get<bool>());
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("running"));
	//報告を続けても、鍵の期限は延びない (20 分 + 片付け 1 分)
	for (int i = 0; i < 4; ++i) {
		w.net.now += 4 * kRunMinute;
		(void)runner.report();
	}
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("reason").get<std::string>(), std::string("time_limit"));
	LAPILLI_CHECK_EQ(runner.report().body.at("reason").get<std::string>(), std::string("key_expired"));
	//同じ中身の依頼は、人が片付けるまで出せない
	LAPILLI_CHECK_EQ(denied(w, w.order("shot-1b", Json{{"input", Json{{"date", "shot-1"}}}})), std::string("same_request_unknown"));
	LAPILLI_CHECK_EQ(w.human("requests/" + id_of(row) + "/resolve", Json{{"conclusion", "failed"}}).status, 200);
	LAPILLI_CHECK_EQ(w.human("requests/" + id_of(row) + "/resolve", Json{{"conclusion", "failed"}}).status, 409);
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("unknown"));	//「不明」のまま、結論を横に残す
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("resolution").at("conclusion").get<std::string>(), std::string("failed"));
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("rejected"));
	LAPILLI_CHECK_EQ(w.submit(w.order("shot-1c", Json{{"input", Json{{"date", "shot-1"}}}})).body.at("run").at("state").get<std::string>(), std::string("reserved"));
}

LAPILLI_TEST("T9 縛った値が 1 つだけ違う起動は断り、起動口を呼ばない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	FakeLauncher launcher{w, provider};
	const auto row = reserve(w, "shot-1");
	const auto ask = FakeLauncher::ask_of(row);
	const auto attempt = row.at("attemptId").get<std::string>();
	const std::vector<std::pair<Json, std::string>> wrong = {
		{Json{{"operation", "serve"}}, "binding_mismatch"},
		{Json{{"service", "ergo"}}, "binding_mismatch"},
		{Json{{"profile", "small"}}, "binding_mismatch"},
		{Json{{"target", "claude-b"}}, "binding_mismatch"},
		{Json{{"workflowVersion", "4"}}, "binding_mismatch"},
		{Json{{"requestHash", std::string(64, 'c')}}, "binding_mismatch"},
		{Json{{"ledgerEpoch", "e1-0000000000000000"}}, "stale_epoch"},
		{Json{{"attemptId", attempt.substr(0, attempt.size() - 1) + (attempt.back() == 'A' ? "B" : "A")}}, "unknown_attempt"},
		{Json{{"attemptId", "e0-0000000000000000.x"}}, "stale_epoch"},
	};
	for (const auto& [more, reason] : wrong) LAPILLI_CHECK_EQ(launcher.launch(merged(ask, more)), reason);
	//任せていない拠点は起動できず、予約も見えない
	FakeLauncher stranger{w, provider, "site-b"};
	LAPILLI_CHECK_EQ(stranger.launch(ask), std::string("not_allowed_here"));
	LAPILLI_CHECK(w.reserved("site-b").empty());
	LAPILLI_CHECK_EQ(provider.calls, 0);
	//起動を許す前の claim
	LAPILLI_CHECK_EQ((FakeRunner{w, attempt}.claim()), std::string("not_launched"));
	LAPILLI_CHECK_EQ(w.starts.load(), 0);
	LAPILLI_CHECK_EQ(launcher.launch(ask), std::string());	//正しい値なら、まだ使える
}

LAPILLI_TEST("T9 鍵なし・資格違い・能力違い・使用済み・期限切れ・取り消し済みの claim は、製品を始めない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(w.call("POST", "/v1/session-runs/attempts/claim", runner.claim_body()).status, 401);	//資格なし
	w.credentials["none"] = std::string(43, 'x');
	runner.target = "none";
	LAPILLI_CHECK_EQ(runner.claim(), std::string("unauthorized"));
	runner.target = "claude-b";	//別の起動先の、本物の資格
	LAPILLI_CHECK_EQ(runner.claim(), std::string("not_allowed_here"));
	runner.target = "claude-a";
	LAPILLI_CHECK_EQ(runner.claim(Json{{"contractVersion", "cc-session-run/2"}}), std::string("contract_version_mismatch"));
	LAPILLI_CHECK_EQ(runner.claim(Json{{"ledgerEpoch", "e1-0000000000000000"}}), std::string("stale_epoch"));
	LAPILLI_CHECK_EQ(runner.claim(Json{{"describe", Json{{"vulkan", "cpu"}, {"executableSha256", std::string(64, 'd')}}}}), std::string("capability_mismatch"));
	LAPILLI_CHECK_EQ(runner.claim(Json{{"describe", Json{{"vulkan", "none"}, {"executableSha256", kExecutableSha}}}}), std::string("capability_mismatch"));
	LAPILLI_CHECK_EQ(runner.claim(Json{{"describe", Json{{"executableSha256", kExecutableSha}}}}), std::string("capability_mismatch"));
	LAPILLI_CHECK_EQ(runner.claim(Json{{"nonce", "short"}}), std::string("invalid_body"));
	//鍵が無い報告と結果
	for (const char* path : {"report", "finish"}) LAPILLI_CHECK_EQ(w.call("POST", std::string("/v1/session-runs/attempts/") + path, runner.finish_body()).status, 401);
	LAPILLI_CHECK_EQ(w.starts.load(), 0);
	//断られても鍵は使われていない。正しければ取れる
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ((FakeRunner{w, runner.attempt_id}.claim()), std::string("already_claimed"));
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	LAPILLI_CHECK_EQ((FakeRunner{w, runner.attempt_id}.claim()), std::string("already_claimed"));
	LAPILLI_CHECK_EQ(runner.claim(), std::string("run_over"));
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
	//期限切れ
	auto late = launched(w, provider, reserve(w, "shot-2"));
	w.net.now += 15 * kRunMinute;
	LAPILLI_CHECK_EQ(late.claim(), std::string("key_expired"));
	//取り消し済み
	const auto cancelled = reserve(w, "shot-3");
	auto stopped = launched(w, provider, cancelled);
	LAPILLI_CHECK(w.call("POST", "/v1/session-runs/requests/" + id_of(cancelled) + "/cancel").body.at("cancelled").get<bool>());
	LAPILLI_CHECK_EQ(stopped.claim(), std::string("key_revoked"));
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
}

LAPILLI_TEST("長い文は、登録の textKeys に書いた欄だけに入り、改行のままランナーに届く") {
	RunWorld w;
	FakeProvider provider;
	w.ready();
	for (const auto& keys : {Json::array({"prompt"}), Json("date"), Json(nullptr)}) {
		LAPILLI_CHECK_EQ(w.human("workflows", workflow_form(Json{{"version", "4"}, {"operations", Json::array({capture_operation(Json{{"textKeys", keys}})})}})).status, 400);
	}
	LAPILLI_CHECK_EQ(w.human("workflows", workflow_form(Json{{"version", "4"}, {"operations", Json::array({capture_operation(Json{{"textKeys", Json::array({"date"})}})})}})).status, 200);
	const Json version{{"workflow", Json{{"id", "studio-shot"}, {"version", "4"}, {"definitionHash", kDefinition}}}};
	std::string text = "1 行目\n\t2 行目 \"引用\"\n";
	while (text.size() + 3 <= session_runs::kMaxLongText) text += "字";
	auto runner = launched(w, provider, reserve(w, "k-long", merged(version, Json{{"input", Json{{"date", text}, {"frame", 1}}}})));
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.work.at("input").at("date").get<std::string>(), text);
	//ほかの欄は短いまま。長すぎる物は、記録も残さずに断る
	LAPILLI_CHECK_EQ(denied(w, w.order("k-other", merged(version, Json{{"input", Json{{"frame", text}}}}))), std::string("input_out_of_scope"));
	LAPILLI_CHECK_EQ(w.submit(w.order("k-over", merged(version, Json{{"input", Json{{"date", std::string(session_runs::kMaxLongText + 1, 'x')}}}}))).status, 400);
}

LAPILLI_TEST("T11 登録の範囲の外・版違い・止めた・人の判断が要る依頼には、鍵を出さない") {
	RunWorld w;
	FakeProvider provider;
	LAPILLI_CHECK_EQ(denied(w, w.order("k-0")), std::string("workflow_not_registered"));
	w.ready();
	const auto workflow = [](const Json& more) { return Json{{"workflow", merged(Json{{"id", "studio-shot"}, {"version", "3"}, {"definitionHash", kDefinition}}, more)}}; };
	const std::vector<std::pair<Json, std::string>> wrong = {
		{Json{{"requester", "other"}}, "not_owner_request"},
		{workflow(Json{{"id", "studio-shots"}}), "workflow_not_registered"},
		{workflow(Json{{"version", "2"}}), "workflow_version_mismatch"},
		{workflow(Json{{"version", "3.0"}}), "workflow_version_mismatch"},
		{workflow(Json{{"definitionHash", std::string(64, 'e')}}), "workflow_definition_mismatch"},
		{Json{{"service", "ergo"}}, "operation_out_of_scope"},
		{Json{{"operation", "captures"}}, "operation_out_of_scope"},
		{Json{{"operation", "publish"}}, "needs_human_decision"},
		{Json{{"profile", "CPU"}}, "profile_out_of_scope"},
		{Json{{"target", "claude-c"}}, "target_out_of_scope"},
		{Json{{"input", Json{{"frames", 5}}}}, "input_out_of_scope"},
		{Json{{"input", Json{{"date", std::string(501, 'x')}}}}, "input_out_of_scope"},
	};
	int serial = 0;
	for (const auto& [more, reason] : wrong) LAPILLI_CHECK_EQ(denied(w, w.order("k-" + std::to_string(++serial), more)), reason);
	//起動先の確認を外すと、出なくなる
	LAPILLI_CHECK_EQ(w.human("targets/claude-a/state", Json{{"verified", false}}).status, 200);
	LAPILLI_CHECK_EQ(denied(w, w.order("k-unverified")), std::string("target_not_verified"));
	LAPILLI_CHECK_EQ(w.human("targets/claude-a/state", Json{{"verified", true}}).status, 200);
	//止めたワークフロー。出してあった鍵も取り消す
	const auto row = reserve(w, "k-waiting");
	auto running = launched(w, provider, reserve(w, "k-running"));
	LAPILLI_CHECK_EQ(running.claim(), std::string());
	LAPILLI_CHECK_EQ(w.human("workflows/studio-shot/state", Json{{"enabled", false}}).status, 200);
	LAPILLI_CHECK_EQ(denied(w, w.order("k-stopped")), std::string("workflow_disabled"));
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("cancelled"));
	const auto before = provider.calls;
	FakeLauncher launcher{w, provider};
	LAPILLI_CHECK_EQ(launcher.launch(FakeLauncher::ask_of(row)), std::string("key_revoked"));
	launcher.tick();
	LAPILLI_CHECK_EQ(provider.calls, before);
	LAPILLI_CHECK(running.report().body.at("cancel").get<bool>());	//動いている物には、止めるよう伝える
	LAPILLI_CHECK_EQ(running.finish(Json{{"outcome", "cancelled"}, {"exitCode", nullptr}}).body.at("state").get<std::string>(), std::string("cancelled"));
	//断った依頼も、同じキーなら同じ答え
	LAPILLI_CHECK(w.submit(w.order("k-stopped")).body.at("duplicate").get<bool>());
	LAPILLI_CHECK_EQ(w.starts.load(), 1);
}

LAPILLI_TEST("T11 同時の数・1 日の数・同じ依頼・続けて失敗した数の上限") {
	RunWorld w;
	w.ready(workflow_form(Json{{"limits", Json{{"maxConcurrent", 2}, {"maxPerDay", 4}, {"maxConsecutiveFailures", 2}}}}));
	FakeProvider provider;
	auto first = launched(w, provider, reserve(w, "a"));
	LAPILLI_CHECK_EQ(denied(w, w.order("a-again", Json{{"input", Json{{"date", "a"}}}})), std::string("same_request_active"));
	auto second = launched(w, provider, reserve(w, "b"));
	LAPILLI_CHECK_EQ(denied(w, w.order("c")), std::string("concurrency_limit"));
	LAPILLI_CHECK_EQ(first.claim(), std::string());
	LAPILLI_CHECK_EQ(second.claim(), std::string());
	//見えなくなった物も、鍵の期限までは数える
	w.net.now += 6 * kRunMinute;
	LAPILLI_CHECK_EQ(denied(w, w.order("d")), std::string("stopped_after_failures"));	//2 つ続けて見失った
	LAPILLI_CHECK_EQ(w.human("workflows/studio-shot/state", Json{{"enabled", true}}).status, 200);
	LAPILLI_CHECK_EQ(denied(w, w.order("e")), std::string("concurrency_limit"));
	LAPILLI_CHECK_EQ(first.finish_status(), std::string("accepted"));
	LAPILLI_CHECK_EQ(second.finish_status(), std::string("accepted"));
	(void)reserve(w, "f");
	(void)reserve(w, "g");
	for (const char* key : {"f", "g"}) LAPILLI_CHECK_EQ(w.call("POST", "/v1/session-runs/requests/" + w.submit(w.order(key)).body.at("run").at("requestId").get<std::string>() + "/cancel").status, 200);
	LAPILLI_CHECK_EQ(denied(w, w.order("h")), std::string("daily_limit"));	//取り消した物も、発行した数に入る
	LAPILLI_CHECK_EQ(provider.calls, 2);
	//数え直すのは日本時間の 0:00
	w.net.now = 1798556399999;	//2026-12-29 23:59:59.999
	LAPILLI_CHECK_EQ(denied(w, w.order("i")), std::string("daily_limit"));
	w.net.now += 1;
	(void)reserve(w, "j");
}

LAPILLI_TEST("使用量の上限で断られたら、送り直さずに止め、時刻が来るか人が解くまで出さない") {
	RunWorld w;
	w.ready();
	const auto refuse = [&](const std::string& key, const Json& more) {
		const auto row = reserve(w, key);
		const auto waiting = reserve(w, key + "-next");
		LAPILLI_CHECK(w.site("site-a", "POST", "/launch", FakeLauncher::ask_of(row)).body.at("granted").get<bool>());
		const auto receipt = merged(Json{{"schemaVersion", 1}, {"attemptId", row.at("attemptId")}, {"result", "refused"}, {"reason", "usage_limit"}}, more);
		LAPILLI_CHECK(w.site("site-a", "POST", "/receipt", receipt).body.at("recorded").get<bool>());
		LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("failed"));
		LAPILLI_CHECK_EQ(w.run(id_of(row)).at("reason").get<std::string>(), std::string("launch_refused:usage_limit"));
		LAPILLI_CHECK_EQ(w.run(id_of(waiting)).at("reason").get<std::string>(), std::string("usage_limit"));
		LAPILLI_CHECK(w.reserved().empty());
		LAPILLI_CHECK_EQ(denied(w, w.order(key + "-after")), std::string("usage_limit"));
	};
	refuse("a", Json{{"blockedUntil", shared::format_iso_ms(w.net.now + 30 * kRunMinute)}});
	w.net.now += 30 * kRunMinute;
	refuse("b", Json::object());	//時刻が分からなければ、人が解くまで
	w.net.now += 600 * kRunMinute;
	LAPILLI_CHECK_EQ(denied(w, w.order("c")), std::string("usage_limit"));
	LAPILLI_CHECK_EQ(w.human("targets/claude-a/state", Json{{"verified", true}}).status, 200);
	(void)reserve(w, "d");
}

LAPILLI_TEST("撮影と常駐サービスの成否を混ぜず、片付いていなければ成功にしない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	int serial = 0;
	const auto start = [&](const std::string& operation) {
		const auto row = reserve(w, "n-" + std::to_string(++serial), Json{{"operation", operation}});
		auto runner = launched(w, provider, row);
		LAPILLI_CHECK_EQ(runner.claim(), std::string());
		return std::pair{runner, id_of(row)};
	};
	const auto over = [&](std::pair<FakeRunner, std::string>& run, const Json& more) {
		LAPILLI_CHECK_EQ(run.first.finish_status(more), std::string("accepted"));
		const auto view = w.run(run.second);
		//続けて失敗した数で止まらないように
		LAPILLI_CHECK_EQ(w.human("workflows/studio-shot/state", Json{{"enabled", true}}).status, 200);
		return view.at("state").get<std::string>() + " " + (view.at("reason").is_null() ? "" : view.at("reason").get<std::string>());
	};
	const auto health = [](bool ok) { return Json{{"health", Json{{"httpStatus", 200}, {"ok", ok}}}}; };
	auto shot = start("capture");
	LAPILLI_CHECK_EQ(shot.first.report(health(true)).body.at("reason").get<std::string>(), std::string("health_not_expected"));
	LAPILLI_CHECK_EQ(over(shot, Json{{"exitCode", 3}}), std::string("failed exit_code"));
	auto left = start("capture");
	LAPILLI_CHECK_EQ(over(left, Json{{"cleanup", Json{{"state", "leftover"}, {"remaining", 2}}}}), std::string("failed leftover_processes"));
	auto unsure = start("capture");
	LAPILLI_CHECK_EQ(over(unsure, Json{{"cleanup", Json{{"state", "unknown"}, {"remaining", nullptr}}}}), std::string("failed cleanup_unknown"));
	auto idle = start("capture");
	LAPILLI_CHECK_EQ(over(idle, Json{{"productStarted", false}}), std::string("failed product_not_started"));
	//HTTP 200 でも、本文の ok が false なら劣化で、成功にしない
	auto sick = start("serve");
	LAPILLI_CHECK(sick.first.report(health(false)).body.at("accepted").get<bool>());
	LAPILLI_CHECK_EQ(w.run(sick.second).at("product").at("state").get<std::string>(), std::string("degraded"));
	LAPILLI_CHECK_EQ(over(sick, Json::object()), std::string("failed health_not_ok"));
	auto silent = start("serve");
	LAPILLI_CHECK_EQ(over(silent, Json::object()), std::string("failed health_not_ok"));
	auto fine = start("serve");
	LAPILLI_CHECK(fine.first.report(health(true)).body.at("accepted").get<bool>());
	LAPILLI_CHECK_EQ(w.run(fine.second).at("product").at("state").get<std::string>(), std::string("ready"));
	LAPILLI_CHECK_EQ(over(fine, Json{{"exitCode", 143}}), std::string("succeeded "));	//止めた常駐サービスの終了コードは見ない
	//調べられないのに「残り 0」とは書けない
	auto liar = start("capture");
	LAPILLI_CHECK_EQ(liar.first.finish(Json{{"cleanup", Json{{"state", "unknown"}, {"remaining", 0}}}}).status, 400);
	LAPILLI_CHECK_EQ(liar.first.finish(Json{{"cleanup", Json{{"state", "clean"}, {"remaining", nullptr}}}}).status, 400);
	LAPILLI_CHECK_EQ(liar.first.finish(Json{{"artifacts", Json::array()}}).detail(), std::string("body.artifacts: unknown key"));
}

LAPILLI_TEST("結果を置いた枝とコミットは、そのまま残す。知らない欄や形の違う物は受けず、別のコミットは違う結果と数える") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK(w.run(id_of(row)).at("evidence").is_null());
	const std::string commit(40, 'a');
	const Json files{{"ref", "claude/run-1-files"}, {"commit", std::string(64, 'b')}, {"count", 2}};
	const Json good{{"repository", "ludiars/runs"}, {"ref", "claude/run-1"}, {"commit", commit}, {"files", files}};
	for (const Json& more : {Json{{"commit", "main"}}, Json{{"commit", std::string(40, 'G')}}, Json{{"url", "https://x"}}, Json{{"files", Json{{"ref", "x"}}}}, Json{{"filesProblem", "too_large"}}, Json{{"repository", "a b"}}}) {
		LAPILLI_CHECK_EQ(runner.finish(Json{{"evidence", merged(good, more)}}).status, 400);
	}
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"evidence", good}}), std::string("accepted"));
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"evidence", good}}), std::string("duplicate"));
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"evidence", merged(good, Json{{"commit", std::string(40, 'c')}})}}), std::string("rejected"));
	const auto view = w.run(id_of(row));
	LAPILLI_CHECK_EQ(view.at("state").get<std::string>(), std::string("succeeded"));
	LAPILLI_CHECK_EQ(view.at("evidence"), good);
	LAPILLI_CHECK_EQ(view.at("acceptance").get<std::string>(), std::string("not_checked"));
}

LAPILLI_TEST("答えの文は、読む口だけが返し、一覧には様子だけを出す。30 日で消す") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	const auto path = "/v1/admin/session-runs/requests/" + id_of(row) + "/answer";
	LAPILLI_CHECK(w.run(id_of(row)).at("answer").is_null());
	LAPILLI_CHECK_EQ(w.call("GET", path).error(), std::string("answer_not_kept"));
	LAPILLI_CHECK_EQ(w.call("GET", "/v1/admin/session-runs/requests/x/answer").error(), std::string("request_not_found"));
	const Json good{{"text", "<b>1</b>\n\t答え"}, {"bytes", 90000}, {"cut", true}};
	for (const Json& more : {Json{{"text", std::string(session_runs::kMaxAnswerText + 1, 'a')}}, Json{{"text", "a\rb"}}, Json{{"problem", "not_text"}}, Json{{"cut", 1}}, Json{{"sha256", "x"}}}) {
		LAPILLI_CHECK_EQ(runner.finish(Json{{"answer", merged(good, more)}}).status, 400);
	}
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"answer", good}}), std::string("accepted"));
	//同じ結果の送り直しで、文は替わらない
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"answer", Json{{"problem", "unreadable"}}}}), std::string("duplicate"));
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("answer"), (Json{{"state", "kept"}, {"bytes", 90000}, {"cut", true}}));
	LAPILLI_CHECK(!w.admin_view().dump().contains("<b>"));
	const auto read = w.call("GET", path);
	LAPILLI_CHECK_EQ(read.status, 200);
	LAPILLI_CHECK_EQ(read.body.at("answer").at("text"), good.at("text"));
	//公開側では組織の管理者だけ。鍵を持つ道具と画面の AI には、管理者の画面からでも渡さない
	http::RequestContext seen;
	seen.public_side = true;
	LAPILLI_CHECK_EQ(w.call("GET", path, Json(), seen).status, 403);
	seen.viewer.is_admin = true;
	LAPILLI_CHECK_EQ(w.call("GET", path, Json(), seen).status, 200);
	seen.client = "client-1";
	LAPILLI_CHECK_EQ(w.call("GET", path, Json(), seen).error(), std::string("human_only"));
	seen.client.reset();
	seen.assistant.emplace().reads_pages = true;
	LAPILLI_CHECK_EQ(w.call("GET", path, Json(), seen).error(), std::string("human_only"));
	w.net.now += 31LL * 24 * 60 * kRunMinute;
	w.ledger->sweep();
	LAPILLI_CHECK_EQ(w.run(id_of(row)).at("answer").at("state").get<std::string>(), std::string("expired"));
	LAPILLI_CHECK_EQ(w.call("GET", path).error(), std::string("answer_not_kept"));
}

LAPILLI_TEST("長い答えの文も、取れなかったわけも、結果を妨げない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	const std::string longest(session_runs::kMaxAnswerText, '"');
	LAPILLI_CHECK_EQ(runner.finish_status(Json{{"answer", Json{{"text", longest}, {"bytes", 65536}, {"cut", false}}}}), std::string("accepted"));
	LAPILLI_CHECK_EQ(w.ledger->answer_of(id_of(row))->at("text").get<std::string>(), longest);
	const auto next = reserve(w, "shot-2");
	auto other = launched(w, provider, next);
	LAPILLI_CHECK_EQ(other.claim(), std::string());
	LAPILLI_CHECK_EQ(other.finish_status(Json{{"answer", Json{{"problem", "not_text"}}}}), std::string("accepted"));
	LAPILLI_CHECK_EQ(w.state(id_of(next)), std::string("succeeded"));
	LAPILLI_CHECK_EQ(w.run(id_of(next)).at("answer"), (Json{{"state", "problem"}, {"problem", "not_text"}}));
	LAPILLI_CHECK(!w.ledger->answer_of(id_of(next)));
}

LAPILLI_TEST("クラウドの起動先の結果を自分の名前で届けられるのは、人が取り次ぎ役に登録したワーカーだけ") {
	RunWorld w;
	w.ready();
	const auto target = [&](const Json& more) {
		return w.human("targets", merged(Json{{"schemaVersion", 1}, {"id", "claude-a"}, {"provider", "claude-cloud"}, {"environmentId", "env"}, {"launcherSite", "site-a"}, {"relayWorker", "concordia_worker_a"}}, more));
	};
	LAPILLI_CHECK_EQ(target(Json{{"provider", "worker"}}).status, 400);
	const auto made = target(Json::object());
	LAPILLI_CHECK_EQ(made.status, 200);
	w.credentials["claude-a"] = made.body.at("exchangeCredential").get<std::string>();
	LAPILLI_CHECK_EQ(w.human("targets/claude-a/state", Json{{"verified", true}}).status, 200);
	LAPILLI_CHECK_EQ(w.admin_view().at("targets").at(0).at("relayWorker").get<std::string>(), std::string("concordia_worker_a"));
	LAPILLI_CHECK(w.admin_view().at("targets").at(1).at("relayWorker").is_null());
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	const auto deliver = [&](const std::string& worker) { return session_runs::answer_recovered(*w.ledger, worker, runner.finish_body().dump()).status; };
	LAPILLI_CHECK_EQ(deliver("concordia_worker_a"), 401);	//まだだれも実行権を持っていない
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(deliver("concordia_worker_b"), 401);
	//途絶えて「不明」になった後でも受ける
	w.net.now += 6 * kRunMinute;
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("unknown"));
	LAPILLI_CHECK_EQ(deliver("concordia_worker_a"), 200);
	LAPILLI_CHECK_EQ(w.state(id_of(row)), std::string("succeeded"));
}

LAPILLI_TEST("同じキーで中身が違えば断り、30 日の後も同じキーは動かない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto order = w.order("shot-1");
	const auto row = reserve(w, "shot-1");
	LAPILLI_CHECK_EQ(w.submit(merged(order, Json{{"profile", "small"}})).error(), std::string("conflict"));
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	w.net.now += 31LL * 24 * 60 * kRunMinute;
	w.ledger->sweep();
	const auto again = w.submit(order);
	LAPILLI_CHECK(again.body.at("duplicate").get<bool>());
	LAPILLI_CHECK_EQ(again.body.at("run").at("state").get<std::string>(), std::string("succeeded"));
	LAPILLI_CHECK(w.reserved().empty());
	LAPILLI_CHECK(w.admin_view().at("runs").at(0).at("events").empty());	//細かい記録は消えている
	LAPILLI_CHECK_EQ(w.submit(merged(order, Json{{"profile", "small"}})).error(), std::string("conflict"));
}

LAPILLI_TEST("試行の番号を実行権と一緒に渡し、渡した先だけを「渡した」と答える") {
	RunWorld w;
	w.ready();
	const auto made = w.human("targets", Json{{"schemaVersion", 1}, {"id", "claude-a"}, {"provider", "claude-cloud"}, {"environmentId", "env"}, {"launcherSite", "site-a"}, {"relayWorker", "concordia_worker_a"}});
	w.credentials["claude-a"] = made.body.at("exchangeCredential").get<std::string>();
	LAPILLI_CHECK_EQ(w.human("targets/claude-a/state", Json{{"verified", true}}).status, 200);
	auto submission = session_runs::parse_submission(lapilli::json::stringify(w.order("shot-1"))).value.value();
	submission.workflow_attempt = session_runs::WorkflowAttempt{"run-1", "build", 2};
	LAPILLI_CHECK(w.ledger->submit(submission).kind == session_runs::SubmitAnswer::Kind::Recorded);
	const auto row = w.reserved().at(0);
	const auto assigned = [&](const std::string& worker, std::int64_t attempt = 2) { return w.ledger->assigned(worker, {"run-1", "build", attempt}); };
	FakeProvider provider;
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK(!assigned("concordia_worker_a"));	//まだ渡していない
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.work.at("workflowAttempt"), (Json{{"workflowRunId", "run-1"}, {"nodeId", "build"}, {"attempt", 2}}));
	LAPILLI_CHECK(assigned("concordia_worker_a"));
	LAPILLI_CHECK(!assigned("concordia_worker_b"));
	LAPILLI_CHECK(!assigned("concordia_worker_a", 1));
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	LAPILLI_CHECK(assigned("concordia_worker_a"));	//終わった後に届く記録も捨てない
	LAPILLI_CHECK(!w.run(id_of(reserve(w, "shot-2"))).contains("workflowAttempt"));
}

LAPILLI_TEST("ワークフローの試行の番号は、Cc の中からだけ付き、同じ仕事を重ねない") {
	RunWorld w;
	w.ready();
	const Json place{{"workflowRunId", "run-1"}, {"nodeId", "shoot"}, {"attempt", 1}};
	LAPILLI_CHECK_EQ(w.submit(w.order("shot-0", Json{{"workflowAttempt", place}})).detail(), std::string("body.workflowAttempt: unknown key"));	//外からは名乗れない
	const auto inside = [&](const std::string& key, const std::string& run, std::int64_t attempt) {
		auto submission = session_runs::parse_submission(lapilli::json::stringify(w.order(key, Json{{"input", Json{{"date", "shot-1"}}}}))).value.value();
		submission.workflow_attempt = session_runs::WorkflowAttempt{run, "shoot", attempt};
		return w.ledger->submit(submission);
	};
	using Answer = session_runs::SubmitAnswer::Kind;
	const auto first = inside("shot-1", "run-1", 1);
	LAPILLI_CHECK(first.kind == Answer::Recorded);
	LAPILLI_CHECK_EQ(first.run.at("workflowAttempt"), place);
	LAPILLI_CHECK(inside("shot-1", "run-1", 1).kind == Answer::Duplicate);
	LAPILLI_CHECK(inside("shot-1", "run-1", 2).kind == Answer::Conflict);	//同じキーを、別の試行に使い回さない
	LAPILLI_CHECK(w.submit(w.order("shot-1")).error() == "conflict");
	const auto other = inside("shot-2", "run-2", 1);	//別の実行からでも、同じ仕事は 1 つずつ
	LAPILLI_CHECK_EQ(other.run.at("reason").get<std::string>(), std::string("same_request_active"));
}

LAPILLI_TEST("鍵・資格・ランナーの乱数は、DB・一覧・起動役への答え・ログに出ない") {
	RunWorld w;
	w.ready();
	FakeProvider provider;
	const auto row = reserve(w, "shot-1");
	auto runner = launched(w, provider, row);
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	(void)runner.report();
	(void)w.submit(w.order("shot-2"));
	const auto seen = w.admin_view().dump() + w.run(id_of(row)).dump() + w.reserved().dump() + w.database_bytes() + [&] {
		std::string out;
		for (const auto& line : w.logs) out += line;
		return out;
	}();
	for (const auto& value : {runner.key, runner.nonce, w.credentials.at("claude-a"), w.credentials.at("claude-b"), kRunSecret}) LAPILLI_CHECK(!seen.contains(value));
	LAPILLI_CHECK(!w.admin_view().dump().contains(runner.attempt_id));
}

LAPILLI_TEST("口の守り: 切・公開側・人の証明・知らない道") {
	RunWorld w;
	w.ready();
	http::RequestContext outside;
	outside.public_side = true;
	LAPILLI_CHECK(w.call("POST", "/v1/session-runs", w.order("x"), outside).status >= 401);
	LAPILLI_CHECK_EQ(w.call("POST", "/v1/session-runs/attempts/claim", Json::object(), outside).error(), std::string("not_public"));
	auto browser = InboundSites::request("POST", "/v1/session-runs", w.order("x").dump());
	browser.headers.emplace_back("origin", "http://127.0.0.1:11111");
	LAPILLI_CHECK(w.send(browser).status != 200);
	auto far = InboundSites::request("POST", "/v1/session-runs/attempts/claim", "{}");
	far.remote_address = "203.0.113.5";
	LAPILLI_CHECK_EQ(w.send(far).error(), std::string("remote_not_allowed"));
	http::RequestContext tool;
	tool.client = "client-1";
	tool.admin_actor = web_sso::AdminActor::Allowed;
	LAPILLI_CHECK_EQ(w.call("POST", "/v1/session-runs", w.order("x"), tool).error(), std::string("human_only"));
	//登録・停止・片付け・再開は、人の証明が無ければ何も変えない
	for (const char* path : {"targets", "workflows", "targets/claude-a/state", "workflows/studio-shot/state", "requests/x/resolve", "ledger/restored", "ledger/resume"}) {
		LAPILLI_CHECK(w.call("POST", std::string("/v1/admin/session-runs/") + path, workflow_form()).status >= 401);
		LAPILLI_CHECK_EQ(w.call("POST", std::string("/v1/admin/session-runs/") + path, workflow_form(), tool).error(), std::string("human_only"));
	}
	LAPILLI_CHECK_EQ(w.site("site-a", "POST", "/launches", Json::object()).status, 404);
	LAPILLI_CHECK_EQ(w.call("GET", "/v1/nexus/session-runs").status, 401);
	LAPILLI_CHECK_EQ(w.call("GET", "/v1/session-runs/other").status, 404);
	LAPILLI_CHECK_EQ(w.call("DELETE", "/v1/session-runs").status, 405);
	LAPILLI_CHECK_EQ(w.human("nothing").status, 404);
	LAPILLI_CHECK(!http::handle_session_runs(w.deps, InboundSites::request("GET", "/v1/session-runsx"), {}));
	w.close();
	for (const char* path : {"/v1/session-runs/ledger", "/v1/nexus/session-runs", "/v1/admin/session-runs"}) LAPILLI_CHECK_EQ(w.call("GET", path).error(), std::string("session_runs_disabled"));
}
LAPILLI_TEST("検収は人が記録したときだけ合格になり、既定有効化の条件は理由つきで返る") {
	RunWorld w;
	//登録が無い間は ready ではない。理由が全部並ぶ
	const auto before = w.call("GET", "/v1/session-runs/ledger").body;
	LAPILLI_CHECK(!before.at("ready").get<bool>());
	LAPILLI_CHECK(before.at("readinessReasons").dump().contains("no_verified_target"));
	LAPILLI_CHECK(before.at("readinessReasons").dump().contains("no_enabled_workflow"));
	w.ready();
	LAPILLI_CHECK(w.call("GET", "/v1/session-runs/ledger").body.at("ready").get<bool>());
	LAPILLI_CHECK(w.admin_view().at("ledger").at("ready").get<bool>());

	FakeProvider provider;
	const auto made = w.submit(w.order("shot-accept"));
	const auto id = made.body.at("run").at("requestId").get<std::string>();
	//まだ終わっていない要求には検収を書けない
	LAPILLI_CHECK_EQ(w.human("requests/" + id + "/acceptance", Json{{"verdict", "passed"}}).status, 409);
	LAPILLI_CHECK_EQ(w.human("requests/nothing/acceptance", Json{{"verdict", "passed"}}).status, 404);
	LAPILLI_CHECK_EQ(w.human("requests/" + id + "/acceptance", Json{{"verdict", "ok"}}).status, 400);
	//人の証明が無い口からは書けない
	LAPILLI_CHECK_EQ(w.call("POST", "/v1/admin/session-runs/requests/" + id + "/acceptance", Json{{"verdict", "passed"}}).status, 403);

	FakeLauncher{w, provider}.tick();
	FakeRunner runner{w, provider.sessions.at(0)};
	LAPILLI_CHECK_EQ(runner.claim(), std::string());
	LAPILLI_CHECK_EQ(runner.finish_status(), std::string("accepted"));
	LAPILLI_CHECK_EQ(w.run(id).at("acceptance").get<std::string>(), std::string("not_checked"));
	LAPILLI_CHECK(w.run(id).at("acceptanceDetail").is_null());

	const auto judged = w.human("requests/" + id + "/acceptance", Json{{"verdict", "failed"}, {"note", "run-check: 答えが無い"}});
	LAPILLI_CHECK_EQ(judged.status, 200);
	const auto run = w.run(id);
	LAPILLI_CHECK_EQ(run.at("state").get<std::string>(), std::string("succeeded"));	//検収は実行の成否を変えない
	LAPILLI_CHECK_EQ(run.at("acceptance").get<std::string>(), std::string("failed"));
	LAPILLI_CHECK(run.at("acceptanceDetail").at("note").get<std::string>().contains("run-check"));
	//人の訂正として書き直せる
	LAPILLI_CHECK_EQ(w.human("requests/" + id + "/acceptance", Json{{"verdict", "passed"}}).status, 200);
	LAPILLI_CHECK_EQ(w.run(id).at("acceptance").get<std::string>(), std::string("passed"));
}
