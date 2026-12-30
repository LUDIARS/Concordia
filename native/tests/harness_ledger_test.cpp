// Domain: harness-ledger
// 判定の記録の台帳: 番号の続き、逆順・重複・欠番・食い違い、数え方、相手と割当の照らし合わせ。割当の一覧と、記録を送る側は偽物。
// 子と管制の本物の接続を通す所は tests/chain/run_relay_test.cpp
#include "harness_ledger/ledger.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

#include <set>

using namespace concordia;
using harness_ledger::AttemptKey;
using lapilli::json::Json;

namespace {

constexpr std::int64_t kStart = 1798600000000;
const std::string kWorker = "concordia_worker_office";
const AttemptKey kKey{"ars", kWorker, kWorker, "run-1", "build", 1};

Json head(const char* kind, const AttemptKey& key = kKey) {
	return Json{{"schemaVersion", 1}, {"kind", kind}, {"orgId", key.org_id}, {"environmentId", key.environment_id}, {"workerId", key.worker_id}, {"workflowRunId", key.workflow_run_id}, {"nodeId", key.node_id},
		{"attempt", key.attempt}};
}
//evaluation を渡さなければ、番号ごとに別の判定
Json event(std::int64_t sequence, const char* decision = "allow", const char* severity = "info", const std::string& evaluation = {}) {
	const auto number = std::to_string(sequence);
	return Json{{"eventId", "e" + number}, {"evaluationId", evaluation.empty() ? "v" + number : evaluation}, {"ruleId", "no-main-push"}, {"sequence", sequence}, {"observedAt", shared::format_iso_ms(kStart + sequence)},
		{"severity", severity}, {"decision", decision}, {"summary", "main への直接の push を止めた"}, {"evidenceRef", nullptr}};
}
Json events(Json list, const AttemptKey& key = kKey) {
	auto out = head("events", key);
	out["events"] = std::move(list);
	return out;
}
Json gap(std::int64_t from, std::int64_t to) {
	auto out = head("gap");
	out.update(Json{{"from", from}, {"to", to}, {"reason", "expired"}});
	return out;
}
Json closing(std::int64_t last, const AttemptKey& key = kKey) {
	auto out = head("close", key);
	out["lastSequence"] = last;
	return out;
}

struct World {
	test::TempDb files;
	std::int64_t now = kStart;
	std::set<AttemptKey> given{kKey};
	std::unique_ptr<harness_ledger::Ledger> ledger;

	World() { restart(); }
	void restart() {
		ledger = std::make_unique<harness_ledger::Ledger>(files.open(), harness_ledger::Ports{.assigned = [this](const AttemptKey& key) { return given.contains(key); }, .now_ms = [this] { return ++now; }});
	}
	session_runs::CallAnswer take(const Json& batch, const std::string& worker = kWorker) { return ledger->take(worker, batch.dump()); }
	//受けて、続けて受けた最後の番号を返す
	std::int64_t put(const Json& batch) {
		const auto answer = take(batch);
		LAPILLI_CHECK_EQ(answer.status, 200);
		return answer.body.at("acked").get<std::int64_t>();
	}
	Json attempt(bool ended = false) {
		return ledger->attempts({.workflow_run_id = "run-1", .ended = [ended](const AttemptKey&) { return ended; }}).at(0);
	}
	std::string collection(bool ended = false) { return attempt(ended).at("collection").get<std::string>(); }
	Json reasons(bool ended = false) { return attempt(ended).at("reasons"); }
	std::vector<std::int64_t> sequences(harness_ledger::EventsQuery query = {.workflow_run_id = "run-1"}) {
		std::vector<std::int64_t> out;
		for (const auto& one : ledger->events(query)) out.push_back(one.at("sequence").get<std::int64_t>());
		return out;
	}
};
using Numbers = std::vector<std::int64_t>;

} // namespace

LAPILLI_TEST("1・3・3・2 の順に届いても、1 件ずつ残り、欠番の間は収集不明のまま、起動し直しても続く") {
	World world;
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(1)}))), 1);
	LAPILLI_CHECK_EQ(world.collection(), std::string("collecting"));
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(3)}))), 1);
	LAPILLI_CHECK_EQ(world.reasons(), Json::array({"waiting_for_earlier"}));
	LAPILLI_CHECK(world.ledger->events({.workflow_run_id = "run-1"}).at(1).at("held").get<bool>());
	world.restart();
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(3)}))), 1);
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(2)}))), 3);
	LAPILLI_CHECK((world.sequences() == Numbers{1, 2, 3}));
	LAPILLI_CHECK_EQ(world.collection(), std::string("collecting"));
	//受けたという答えを無くした送る側が、頭から送り直す
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(1), event(2), event(3)}))), 3);
	LAPILLI_CHECK_EQ(world.put(closing(3)), 3);
	LAPILLI_CHECK_EQ(world.collection(true), std::string("complete"));
	LAPILLI_CHECK((world.sequences() == Numbers{1, 2, 3}));
}

LAPILLI_TEST("先頭が欠けていれば 0 と答え、終わりの番号に届かない物と、終わりが来ない物は収集不明") {
	World world;
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(2)}))), 0);
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(1)}))), 2);
	LAPILLI_CHECK_EQ(world.collection(), std::string("collecting"));
	LAPILLI_CHECK_EQ(world.reasons(true), Json::array({"not_closed"}));
	LAPILLI_CHECK_EQ(world.put(closing(4)), 2);
	LAPILLI_CHECK_EQ(world.reasons(), Json::array({"tail_missing"}));
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(3), event(4)}))), 4);
	LAPILLI_CHECK_EQ(world.collection(), std::string("complete"));
}

LAPILLI_TEST("送れないと言われた番号は先へ進めるが、収集不明を残す。後から届けば戻る") {
	World world;
	(void)world.put(events(Json::array({event(1)})));
	LAPILLI_CHECK_EQ(world.put(gap(2, 4)), 4);
	LAPILLI_CHECK_EQ(world.put(gap(3, 5)), 5);
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(6)}))), 6);
	LAPILLI_CHECK_EQ(world.put(closing(6)), 6);
	LAPILLI_CHECK_EQ(world.reasons(), Json::array({"lost"}));
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(2), event(3), event(4)}))), 6);
	LAPILLI_CHECK_EQ(world.reasons(), Json::array({"lost"}));
	LAPILLI_CHECK_EQ(world.put(events(Json::array({event(5)}))), 6);
	LAPILLI_CHECK_EQ(world.collection(), std::string("complete"));
}

LAPILLI_TEST("食い違いは先の物を書き換えず、送る側を止めず、収集不明のまま残す") {
	World world;
	(void)world.put(events(Json::array({event(1, "deny", "error"), event(2)})));
	const auto before = world.ledger->events({.workflow_run_id = "run-1"});
	//同じ番号と ID で中身が違う
	auto answer = world.take(events(Json::array({event(1, "allow")})));
	LAPILLI_CHECK_EQ(answer.body, (Json{{"acked", 2}, {"conflicts", 1}}));
	//同じ番号に別の ID
	auto other = event(2);
	other["eventId"] = "other";
	LAPILLI_CHECK_EQ(world.take(events(Json::array({other}))).body.at("conflicts"), Json(2));
	//同じ ID が別の番号
	auto reused = event(3);
	reused["eventId"] = "e1";
	for (int i = 0; i < 2; ++i) LAPILLI_CHECK_EQ(world.take(events(Json::array({reused}))).body, (Json{{"acked", 3}, {"conflicts", 3}}));
	LAPILLI_CHECK_EQ(world.ledger->events({.workflow_run_id = "run-1"}), before);
	(void)world.put(closing(3));
	LAPILLI_CHECK_EQ(world.reasons(), Json::array({"lost", "conflict"}));
	LAPILLI_CHECK_EQ(world.take(closing(9)).body.at("conflicts"), Json(4));
	//終わりの番号より後の記録も、見えるように残す
	World late;
	(void)late.put(closing(1));
	(void)late.put(events(Json::array({event(1), event(2, "deny", "error")})));
	LAPILLI_CHECK((late.sequences() == Numbers{1, 2}));
	LAPILLI_CHECK_EQ(late.reasons(), Json::array({"conflict"}));
}

LAPILLI_TEST("判定は規則の数ではなく回数で数え、警告と阻止が一緒なら阻止とし、警告も隠さない") {
	World world;
	(void)world.put(events(Json::array({event(1), event(2, "warn", "warning"), event(3, "deny", "warning", "both"), event(4, "deny", "error", "both"), event(5, "deny", "error")})));
	LAPILLI_CHECK_EQ(world.attempt().at("evaluations"), (Json{{"allow", 1}, {"warn", 1}, {"deny", 2}, {"deniedWithWarning", 1}}));
	LAPILLI_CHECK((world.sequences({.workflow_run_id = "run-1", .severity = "warning"}) == Numbers{2, 3}));
	LAPILLI_CHECK((world.sequences({.workflow_run_id = "run-1", .node_id = "build", .attempt = 1, .rule_id = "no-main-push", .decision = "deny", .offset = 1, .limit = 1}) == Numbers{4}));
	LAPILLI_CHECK(world.sequences({.workflow_run_id = "run-2"}).empty());
	//判定が 1 件も無いことは、送る側が終わりの番号 0 で言った時だけ分かる
	World quiet;
	(void)quiet.put(closing(0));
	LAPILLI_CHECK_EQ(quiet.collection(true), std::string("complete"));
}

LAPILLI_TEST("ほかの子・渡していない試行・決めた形でない物は断り、何も残さない") {
	World world;
	auto elsewhere = kKey;
	elsewhere.attempt = 2;
	auto organization = kKey;
	organization.org_id = "other";
	LAPILLI_CHECK_EQ(world.take(events(Json::array({event(1)})), "concordia_worker_other").body.at("error"), Json("wrong_worker"));
	for (const auto& key : {elsewhere, organization}) {
		const auto answer = world.take(events(Json::array({event(1)}), key));
		LAPILLI_CHECK_EQ(answer.status, 403);
		LAPILLI_CHECK_EQ(answer.body.at("error"), Json("not_assigned"));
	}
	auto secret = event(1);
	secret["summary"] = "token ghp_" + std::string(36, '1');
	auto command = event(1);
	command["command"] = "git push";
	for (const auto& bad : {secret, command}) {
		const auto answer = world.take(events(Json::array({bad})));
		LAPILLI_CHECK_EQ(answer.status, 400);
		LAPILLI_CHECK(answer.body.dump().find("ghp_") == std::string::npos);
	}
	LAPILLI_CHECK(world.ledger->attempts({}).empty());
	bool refused = false;
	try {
		test::TempDb files;
		harness_ledger::Ledger open(files.open(), {.assigned = {}, .now_ms = [] { return kStart; }});
	} catch (const std::invalid_argument&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("試行ごとに番号を分け、同じ ID を別の試行へ使い回せば食い違いになる") {
	World world;
	auto second = kKey;
	second.attempt = 2;
	world.given.insert(second);
	(void)world.put(events(Json::array({event(1)})));
	auto fresh = event(1);
	fresh["eventId"] = "second-1";
	LAPILLI_CHECK_EQ(world.put(events(Json::array({fresh}), second)), 1);
	auto reused = event(2);
	reused["eventId"] = "e1";
	(void)world.put(events(Json::array({reused}), second));
	const auto shown = world.ledger->attempts({.workflow_run_id = "run-1", .worker_id = kWorker});
	LAPILLI_CHECK_EQ(shown.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(shown.at(0).at("attempt"), Json(2));
	LAPILLI_CHECK_EQ(shown.at(0).at("collection"), Json("unknown"));
	LAPILLI_CHECK_EQ(shown.at(1).at("collection"), Json("collecting"));
}
