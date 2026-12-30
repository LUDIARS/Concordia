// Domain: control-view
// 管制ビューの中身: 欠測・古い観測・未実行・試験FAIL・正式検収待ちを取り違えないこと、予測と実測を分けること。写しは本物、Revisor と子は偽物。
#include "control_view/board.hpp"
#include "state_mirror_support.hpp"

using namespace concordia;
using lapilli::json::Json;

namespace {

//通った審査。版も揃っている
Json passed(const std::string& id = "a") {
	auto record = test::pr_record(id, "test_ok", test::kMirrorStart);
	record["reviewedHeadSha"] = record.at("headSha");
	record["jobId"] = "job-1";
	record["ci"] = Json::array({Json{{"name", "unit"}, {"status", "passed"}, {"durationMs", 1200}}, Json{{"name", "e2e"}, {"status", "passed"}}});
	record["reviewBasis"] = Json{{"attemptId", "job-1"}, {"headSha", record.at("headSha")}, {"reviewPolicyVersion", "p1"}, {"testDefinitionVersion", "t1"}, {"reusedStages", Json::array()}};
	return record;
}
struct World : test::MirrorWorld {
	std::int64_t sequence = 0;
	Json board() { return control_view::board(mirror->view(), nullptr, now); }
	//1 件だけを写しに置き、画面の 1 行にする
	Json row(const Json& record) {
		const auto answer = send(test::envelope("epoch-" + std::to_string(++sequence), 1, "snapshot", now, Json::array({state_mirror::local_pr_item(record)})));
		LAPILLI_CHECK(answer.at("accepted").get<bool>());
		return board().at("reviews").at(0);
	}
	std::string verdict(const Json& record) { return row(record).at("verdict").get<std::string>(); }
};
Json with(Json record, const char* key, Json value) {
	record[key] = std::move(value);
	return record;
}
Json with_tests(std::initializer_list<const char*> states) {
	Json ci = Json::array();
	for (const auto* state : states) ci.push_back(Json{{"name", "t" + std::to_string(ci.size())}, {"status", state}});
	return with(passed(), "ci", std::move(ci));
}
Json with_decision(const char* state, Json score, Json threshold) { return with(passed(), "decision", Json{{"state", state}, {"riskScore", std::move(score)}, {"riskThreshold", std::move(threshold)}}); }

} // namespace

LAPILLI_TEST("Revisor が通しても正式合格とは言わず、正式検収待ちと出す") {
	World world;
	const auto row = world.row(passed());
	LAPILLI_CHECK_EQ(row.at("verdict"), Json("waiting_acceptance"));
	LAPILLI_CHECK_EQ(row.at("revisorPassed"), Json(true));
	LAPILLI_CHECK_EQ(row.at("basisKnown"), Json(true));
	LAPILLI_CHECK_EQ(world.row(with_decision("needs_human", 10, 15)).at("revisorPassed"), Json(false));
	LAPILLI_CHECK_EQ(world.verdict(with_decision("needs_human", 10, 15)), std::string("waiting_acceptance"));
	LAPILLI_CHECK_EQ(world.verdict(with(passed(), "status", "merged")), std::string("merged"));
}

LAPILLI_TEST("未実行・実行できず・分からない検査は未検証、落ちた検査は試験FAIL。点の低さで言い換えない") {
	World world;
	for (const auto* state : {"skipped", "error", "interrupted", "new_word"}) LAPILLI_CHECK_EQ(world.verdict(with_tests({"passed", state})), std::string("unverified"));
	LAPILLI_CHECK_EQ(world.verdict(with_tests({})), std::string("unverified"));
	const auto row = world.row(with_tests({"passed", "failed", "skipped", "error", "running", "new_word"}));
	LAPILLI_CHECK_EQ(row.at("verdict"), Json("test_failed"));
	LAPILLI_CHECK_EQ(row.at("measured"), (Json{{"passed", 1}, {"failed", 1}, {"unrun", 1}, {"error", 1}, {"running", 1}, {"unknown", 1}}));
	LAPILLI_CHECK_EQ(row.at("forecast"), (Json{{"score", "12.5"}, {"threshold", "15"}, {"over", false}}));	//予測は実測と混ざらない
	LAPILLI_CHECK_EQ(world.verdict(with_decision("needs_human", 40, 15)), std::string("score_over"));
	LAPILLI_CHECK_EQ(world.verdict(with_decision("needs_human", nullptr, 15)), std::string("unverified"));
}

LAPILLI_TEST("リスクは大きいほど危ない。しきい値ちょうどは以内で、100 以上はしきい値に依らず高い") {
	World world;
	const auto over = [&](int score, int threshold) { return world.row(with_decision("needs_human", score, threshold)); };
	LAPILLI_CHECK_EQ(over(15, 15).at("forecast").at("over"), Json(false));
	LAPILLI_CHECK_EQ(over(15, 15).at("verdict"), Json("waiting_acceptance"));
	LAPILLI_CHECK_EQ(over(16, 15).at("verdict"), Json("score_over"));
	LAPILLI_CHECK_EQ(over(100, 100).at("forecast").at("over"), Json(true));
	LAPILLI_CHECK_EQ(over(100, 100).at("verdict"), Json("score_over"));
	LAPILLI_CHECK(world.row(with_decision("needs_human", 5, nullptr)).at("forecast").at("over").is_null());
}

LAPILLI_TEST("検査の結果がどの版の物かを分ける。審査中と、審査した head が分からない物は、今の物と言わない") {
	World world;
	const auto moved = with(passed(), "headSha", std::string(40, 'b'));
	LAPILLI_CHECK_EQ(world.row(passed()).at("evidence"), Json("current"));
	LAPILLI_CHECK_EQ(world.row(moved).at("evidence"), Json("previous"));
	LAPILLI_CHECK_EQ(world.row(moved).at("reviewedHead"), Json(std::string(40, 'a')));
	for (const auto* status : {"queued", "running"}) {
		LAPILLI_CHECK_EQ(world.row(with(passed(), "checkStatus", status)).at("evidence"), Json("unsure"));
		LAPILLI_CHECK_EQ(world.row(with(moved, "checkStatus", status)).at("evidence"), Json("unsure"));
	}
	const auto headless = world.row(with(passed(), "reviewedHeadSha", nullptr));
	LAPILLI_CHECK_EQ(headless.at("evidence"), Json("unsure"));
	LAPILLI_CHECK_EQ(headless.at("verdict"), Json("unverified"));
	LAPILLI_CHECK_EQ(world.row(with(moved, "status", "merged")).at("evidence"), Json("current"));
}

LAPILLI_TEST("急ぐ物から並べ、今は不明の物はその後、終わった物は最後") {
	World world;
	const auto named = [](const char* id, Json record) {
		record["id"] = id;
		return state_mirror::local_pr_item(record);
	};
	(void)world.send(test::envelope("epoch-order", 1, "snapshot", world.now, Json::array({named("done", with(passed(), "status", "merged")), named("running", with(passed(), "checkStatus", "running")), named("waiting", passed()),
		named("unrun", with_tests({"skipped"})), named("risky", with_decision("needs_human", 40, 15)), named("failed", with_tests({"failed"}))})));
	auto old = test::envelope("epoch-old", 1, "snapshot", world.now - state_mirror::kFreshMs - 1, Json::array({named("old", with_tests({"failed"}))}));
	old["environmentId"] = "env-home";
	old["workerId"] = "concordia_worker_home";
	LAPILLI_CHECK(world.send(old, {"env-home", "concordia_worker_home", 3}).at("accepted").get<bool>());
	std::string order;
	const auto board = world.board();
	for (const auto& row : board.at("reviews")) order += row.at("id").get<std::string>().substr(9) + " ";
	LAPILLI_CHECK_EQ(order, std::string("failed risky unrun waiting running old done "));
}

LAPILLI_TEST("審査した後で head か決まりが変われば、前の合格を使わない。しきい値の変更は数えない") {
	World world;
	const auto moved = world.row(with(passed(), "headSha", std::string(40, 'b')));
	LAPILLI_CHECK_EQ(moved.at("verdict"), Json("version_changed"));
	LAPILLI_CHECK_EQ(moved.at("changed"), Json::array({"head"}));
	const auto rules = world.row(with(passed(), "basisInForce", Json{{"reviewPolicyVersion", "p2"}, {"decisionPolicyVersion", "d2"}, {"testDefinitionVersion", "t2"}}));
	LAPILLI_CHECK_EQ(rules.at("changed"), Json::array({"reviewPolicy", "testDefinition"}));
	const auto threshold = world.row(with(passed(), "basisInForce", Json{{"reviewPolicyVersion", "p1"}, {"decisionPolicyVersion", "d2"}, {"testDefinitionVersion", "t1"}}));
	LAPILLI_CHECK_EQ(threshold.at("changed"), Json::array());
	//版が付いていない審査と、前の審査の版は、分からないとする
	LAPILLI_CHECK_EQ(world.row(with(passed(), "reviewBasis", nullptr)).at("basisKnown"), Json(false));
	LAPILLI_CHECK_EQ(world.row(with(passed(), "jobId", "job-2")).at("basisKnown"), Json(false));
	LAPILLI_CHECK_EQ(world.verdict(with(with(passed(), "headSha", std::string(40, 'b')), "checkStatus", "queued")), std::string("reviewing"));
}

LAPILLI_TEST("欠番・古い観測・未受信は、最後に見えた値と今の値を分ける") {
	World world;
	LAPILLI_CHECK(control_view::board(nullptr, nullptr, world.now).at("mirror").is_null());	//受ける設定でない
	LAPILLI_CHECK(world.board().at("mirror").empty());	//一度も届いていない
	LAPILLI_CHECK_EQ(world.row(passed()).at("collection"), Json("current"));
	world.now += state_mirror::kFreshMs + 1;
	auto row = world.board().at("reviews").at(0);
	LAPILLI_CHECK_EQ(row.at("collection"), Json("stale"));
	LAPILLI_CHECK_EQ(row.at("verdict"), Json("waiting_acceptance"));	//値は残し、集まり方で今は不明と言う
	(void)world.row(passed());
	(void)world.send(test::envelope("epoch-2", 3, "confirmed", world.now));
	LAPILLI_CHECK_EQ(world.board().at("reviews").at(0).at("collection"), Json("syncing"));
}

LAPILLI_TEST("子が生きていても、Nexus が決めた期限を過ぎた能力は古い") {
	World world;
	const auto until = world.now + 30'000;
	auto items = Json::array({Json{{"subject", "worker/office"}, {"revision", shared::format_iso_ms(world.now)},
								  {"body", Json{{"version", "v1"}, {"route", "wss"}, {"settingsHash", "s"}, {"assignments", 1}, {"keptResults", 0}, {"capabilitiesUntil", shared::format_iso_ms(until)}}}},
		Json{{"subject", "capability/one"}, {"revision", shared::format_iso_ms(world.now)},
			{"body", Json{{"provider", "claude"}, {"model", "m1"}, {"version", nullptr}, {"operations", Json::array({"run"})}, {"efforts", Json::array()}, {"available", true}, {"reason", nullptr},
						 {"observedAt", shared::format_iso_ms(world.now)}, {"expiresAt", shared::format_iso_ms(until)}, {"settingsVersion", nullptr}}}}});
	auto envelope = test::envelope("epoch-w", 1, "snapshot", world.now, std::move(items));
	envelope["source"] = "worker";
	LAPILLI_CHECK(world.send(envelope).at("accepted").get<bool>());
	auto worker = world.board().at("workers").at(0);
	LAPILLI_CHECK_EQ(worker.at("state").at("assignments"), Json(1));
	LAPILLI_CHECK_EQ(worker.at("capabilities").at(0).at("collection"), Json("current"));
	world.now = until;
	worker = world.board().at("workers").at(0);
	LAPILLI_CHECK_EQ(worker.at("collection"), Json("current"));
	LAPILLI_CHECK_EQ(worker.at("capabilities").at(0).at("collection"), Json("stale"));
}
