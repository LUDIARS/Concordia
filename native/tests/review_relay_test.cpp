// Domain: review-relay
// 審査の頼みの台帳と、管制の口 (spec/feature/review-relay.md)。ワーカーの役は、口を直に呼んで代わりをする。
#include "http/review_order_routes.hpp"
#include "review_relay_support.hpp"

using namespace concordia;
using namespace concordia::test;

namespace {

const std::string kOurs = "concordia_worker_a";
const std::string kOther = "concordia_worker_b";

Json accepted_pr(const std::string& head = kHeadA) { return {{"pr", {{"localPrId", "pr-1"}, {"number", 7}, {"headSha", head}, {"jobId", "job-1"}}}}; }
Json ended(const std::string& check, const std::string& head, const std::string& reviewed, const std::string& status = "open") {
	return {{"review", {{"checkStatus", check}, {"prStatus", status}, {"headSha", head}, {"reviewedHeadSha", reviewed}}}};
}
//受け付けられた所まで進めた頼み
std::string reviewing(ReviewDesk& desk, const std::string& key = "order-0001") {
	const auto id = desk.placed(submit_order(kOurs, key));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", id).status, 200);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, accepted_pr()).status, 200);
	return id;
}

} // namespace

LAPILLI_TEST("頼みは、決めた 1 台に渡り、受け付けた head の合格だけが、通ったことになる") {
	ReviewDesk desk({kOurs});
	const auto id = desk.placed(submit_order(kOurs));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, accepted_pr()).status, 409);	//始める前に、受け付けたとは言えない
	const auto given = desk.say(kOurs, "work").body.at("orders");
	LAPILLI_CHECK_EQ(given.size(), std::size_t{1});
	LAPILLI_CHECK(given[0].at("id") == Json(id) && given[0].at("ask").at("body") == Json("## 目的\n直す"));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", id).status, 200);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", id).status, 409);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, accepted_pr()).status, 200);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "close", id, ended("running", kHeadA, "")).status, 400);	//まだ終わっていない
	LAPILLI_CHECK_EQ(desk.say(kOurs, "close", id, ended("test_ok", kHeadA, kHeadA)).body.at("outcome").get<std::string>(), std::string("passed"));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "close", id, ended("failed", kHeadA, kHeadA)).status, 409);	//閉じた物は変わらない
	const auto order = *desk.ledger->find(id);
	LAPILLI_CHECK(order.at("outcome") == Json("passed") && order.at("pr").at("number") == Json(7) && order.at("requestedBy") == Json("user-1"));
	LAPILLI_CHECK(!order.at("ask").contains("body"));
	LAPILLI_CHECK(desk.say(kOurs, "work").body.at("orders").empty());
}

LAPILLI_TEST("違う head の結果や、どの head を見たか言わない合格は、合格にしない") {
	const auto outcome = [](const Json& end) {
		ReviewDesk desk({kOurs});
		const auto id = reviewing(desk);
		LAPILLI_CHECK_EQ(desk.say(kOurs, "close", id, end).status, 200);
		return desk.outcome(id);
	};
	LAPILLI_CHECK_EQ(outcome(ended("test_ok", kHeadB, kHeadB)), std::string("superseded"));
	LAPILLI_CHECK_EQ(outcome(ended("test_ok", kHeadA, kHeadB)), std::string("superseded"));
	LAPILLI_CHECK_EQ(outcome(ended("test_ok", kHeadA, "")), std::string("unknown"));
	LAPILLI_CHECK_EQ(outcome(ended("action_required", kHeadA, kHeadA)), std::string("not_passed"));
	LAPILLI_CHECK_EQ(outcome(ended("failed", kHeadA, "")), std::string("not_passed"));
	LAPILLI_CHECK_EQ(outcome(ended("queued", kHeadA, "", "closed")), std::string("superseded"));
	LAPILLI_CHECK_EQ(outcome(Json{{"reason", "REVISOR_REPOSITORY_NOT_FOUND"}}), std::string("failed"));
}

LAPILLI_TEST("ほかのワーカーは、頼みを見ることも、進めることもできない。任せていないワーカーには頼めない") {
	ReviewDesk desk({kOurs, kOther});
	const auto id = desk.placed(submit_order(kOurs));
	LAPILLI_CHECK(desk.say(kOther, "work").body.at("orders").empty());
	for (const char* op : {"begin", "accepted", "close"}) LAPILLI_CHECK_EQ(desk.say(kOther, op, id, Json{{"reason", "x"}}).status, 404);
	LAPILLI_CHECK_EQ(desk.state(id), std::string("waiting"));
	desk.trusted = {kOther};
	LAPILLI_CHECK_EQ(desk.ledger->order(submit_order(kOurs, "order-0009"), "user-1").status, 409);
	LAPILLI_CHECK_EQ(desk.ledger->list().size(), std::size_t{1});
}

LAPILLI_TEST("同じ番号の頼みは 1 つ。違う中身は断り、上げ直しても続く") {
	ReviewDesk desk({kOurs});
	const auto id = reviewing(desk);
	desk.restart();
	const auto again = desk.ledger->order(submit_order(kOurs), "user-2");
	LAPILLI_CHECK(again.status == 200 && again.body.at("duplicate") == Json(true) && again.body.at("order").at("id") == Json(id));
	auto other = submit_order(kOurs);
	other["ask"]["headRef"] = "feat/other";
	LAPILLI_CHECK_EQ(desk.ledger->order(other, "user-1").status, 409);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "work").body.at("orders")[0].at("state").get<std::string>(), std::string("reviewing"));
}

LAPILLI_TEST("始まらない頼みは流し、答えの無い頼みは、分からないまま閉じる") {
	ReviewDesk desk({kOurs});
	const auto late = desk.placed(submit_order(kOurs));
	desk.now += review_relay::kWaitMs;
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", late).status, 409);
	LAPILLI_CHECK_EQ(desk.outcome(late), std::string("expired"));
	const auto asking = desk.placed(submit_order(kOurs, "order-0003"));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", asking).status, 200);
	const auto running = reviewing(desk, "order-0004");
	//子が見に来ている間は、長い審査を待つ。受け付けられない頼みは、見に来ていても閉じる
	for (std::int64_t at = 0; at <= review_relay::kSilentMs; at += review_relay::kAskMs) {
		desk.now += review_relay::kAskMs;
		(void)desk.say(kOurs, "work");
	}
	LAPILLI_CHECK_EQ(desk.outcome(asking), std::string("unknown"));
	LAPILLI_CHECK_EQ(desk.state(running), std::string("reviewing"));
	desk.now += review_relay::kSilentMs + 1;
	LAPILLI_CHECK_EQ(desk.outcome(running), std::string("unknown"));
}

LAPILLI_TEST("頼みの形は、決めた項目だけ。秘密の形をした物と、git の引数になる物は断る") {
	ReviewDesk desk({kOurs});
	const auto why = [&](const char* name, const Json& value) {
		auto order = submit_order(kOurs);
		order["ask"][name] = value;
		const auto out = desk.ledger->order(order, "user-1");
		return out.status == 400 ? out.body.at("field").get<std::string>() : std::string("taken");
	};
	for (const char* bad : {"", "free", "a/b/c", "../x", "a/..", "a/b c"}) LAPILLI_CHECK_EQ(why("repository", bad), std::string("repository"));
	for (const char* bad : {"", "-x", "a..b", "a b", "a:b", "a@{1}", "/a", "a/", "a.lock", "a\n"}) LAPILLI_CHECK_EQ(why("headRef", bad), std::string("headRef"));
	LAPILLI_CHECK_EQ(why("title", "1\n2"), std::string("title"));
	LAPILLI_CHECK_EQ(why("body", std::string(65 * 1024, 'x')), std::string("body"));
	for (const char* extra : {"fastLane", "force", "bypass"}) LAPILLI_CHECK_EQ(why(extra, true), std::string("unknown field"));
	LAPILLI_CHECK_EQ(why("body", "ghp_" + std::string(35, 'a') + "1"), std::string("body looks like a secret"));
	for (const auto& bad : {review_order(kOurs, "../x", kHeadA), review_order(kOurs, "pr-1", "main")}) LAPILLI_CHECK_EQ(desk.ledger->order(bad, "user-1").status, 400);
	auto merge = submit_order(kOurs);
	merge["kind"] = "merge";
	LAPILLI_CHECK_EQ(desk.ledger->order(merge, "user-1").status, 400);
	LAPILLI_CHECK(desk.ledger->list().empty());
}

LAPILLI_TEST("やり直しは、頼んだ PR と head の審査だけを受け付けた物とする") {
	ReviewDesk desk({kOurs});
	const auto id = desk.placed(review_order(kOurs, "pr-1", kHeadA));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "begin", id, Json{{"before", "job-0"}}).status, 200);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "work").body.at("orders")[0].at("before").get<std::string>(), std::string("job-0"));
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, accepted_pr(kHeadB)).status, 409);
	auto other = accepted_pr();
	other["pr"]["localPrId"] = "pr-2";
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, other).status, 409);
	LAPILLI_CHECK_EQ(desk.say(kOurs, "accepted", id, accepted_pr()).status, 200);
}

LAPILLI_TEST("管制の口: 読むのは管理者か手元だけ、頼むのは人だけ。旗が無ければ、動いていないと答える") {
	ReviewDesk desk({kOurs});
	http::ReviewOrderRouteDeps deps{.states = [] { return Json::array({Json{{"source", "revisor"}}}); }, .ledger = desk.ledger.get()};
	const auto call = [&](const http::RequestContext& who, const std::string& method, const std::string& path, const Json& body = Json::object(), const std::string& from = "192.0.2.1") {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = path;
		request.remote_address = from;
		if (method == "POST") request.body = body.dump();
		const auto response = http::handle_review_orders(deps, request, who).value();
		return std::pair(response.status, lapilli::json::parse(response.body));
	};
	const std::string orders = "/v1/admin/review-orders";
	const std::string states = "/v1/admin/service-states";
	http::RequestContext stranger;	//ログインの無い、離れた人
	stranger.public_side = true;
	http::RequestContext member = stranger;	//ログインはしたが、管理者でない人
	member.viewer.user_id = "user-2";
	http::RequestContext admin = stranger;
	admin.viewer.is_admin = true;
	admin.viewer.user_id = "user-1";
	admin.admin_actor = web_sso::AdminActor::Allowed;
	for (const auto& who : {stranger, member}) {
		for (const auto& path : {orders, states, orders + "/x"}) LAPILLI_CHECK_EQ(call(who, "GET", path).first, 403);
		LAPILLI_CHECK(call(who, "POST", orders, submit_order(kOurs)).first / 100 == 4);
	}
	LAPILLI_CHECK(desk.ledger->list().empty());
	LAPILLI_CHECK_EQ(call(admin, "GET", states).second.at("sources")[0].at("source").get<std::string>(), std::string("revisor"));
	auto assistant = admin;
	assistant.assistant.emplace();
	LAPILLI_CHECK_EQ(call(assistant, "POST", orders, submit_order(kOurs)).first, 403);
	const auto [status, made] = call(admin, "POST", orders, submit_order(kOurs));
	LAPILLI_CHECK(status == 202 && made.at("order").at("requestedBy") == Json("user-1"));
	const auto id = made.at("order").at("id").get<std::string>();
	LAPILLI_CHECK_EQ(call(admin, "GET", orders + "/" + id).second.at("order").at("state").get<std::string>(), std::string("waiting"));
	LAPILLI_CHECK_EQ(call(admin, "GET", orders).second.at("orders").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(call(admin, "GET", orders + "/none").first, 404);
	LAPILLI_CHECK_EQ(call(admin, "POST", states).first, 405);
	deps = {};
	LAPILLI_CHECK_EQ(call(admin, "GET", states).second.at("error").get<std::string>(), std::string("state_not_kept"));
	LAPILLI_CHECK_EQ(call(admin, "POST", orders, submit_order(kOurs)).second.at("error").get<std::string>(), std::string("review_not_open"));
}
