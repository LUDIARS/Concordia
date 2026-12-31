// Domain: execution-worker
// 審査の頼みを Revisor に渡す所。台帳は本物、管制への道は直に渡す偽物、Revisor は決めた動きだけをする偽物。
// 本物の Revisor とつなぐ試験は tests/e2e/review_relay_revisor.mjs
#include "review_relay_support.hpp"
#include "worker/reviews.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

using namespace concordia;
using namespace concordia::test;
using worker::ControlAnswer;
using worker::Reviews;

namespace {

const std::string kWorker = "concordia_worker_a";

struct LedgerControl final : worker::Control {
	ReviewDesk& desk;
	std::mutex mutex;
	std::map<std::string, int> lose;	//台帳は受けたが、答えが届かない (op → 回数)
	explicit LedgerControl(ReviewDesk& to) : desk(to) {}
	ControlAnswer launcher(session_runs::LauncherCall, const std::string&, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer attempt(session_runs::AttemptCall, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer recover(const std::string&) override { return {500, "{}"}; }
	ControlAnswer put(chain::RelayCall call, const std::string& body) override {
		const std::lock_guard lock(mutex);
		LAPILLI_CHECK(call == chain::RelayCall::Review);
		const auto answer = desk.ledger->answer(kWorker, body);
		const auto op = Json::parse(body).at("op").get<std::string>();
		if (lose[op] > 0) return --lose[op], ControlAnswer{504, R"({"error":"control_no_answer"})"};
		return {answer.status, lapilli::json::stringify(answer.body)};
	}
	[[nodiscard]] bool connected() const override { return true; }
	[[nodiscard]] std::string route() const override { return "wss"; }
};

//PR 1 つの Revisor。提出は同じ head なら 1 つにまとめ、やり直しは新しい審査の番号を付ける
struct FakeRevisor {
	std::mutex mutex;
	Json pr;	//無ければ null
	int started = 0;	//始めた審査の数
	int lose = 0;	//始めた後の答えを落とす回数
	int away = 0;	//つながらない回数
	std::vector<std::string> writes;
	std::optional<Reviews::Said> refuse;

	std::optional<Reviews::Said> answer(const std::string& path, const Json& body) {
		const std::lock_guard lock(mutex);
		if (away > 0) return --away, std::nullopt;
		if (body.is_null()) {
			if (pr.is_null() || path != "/v1/local-prs/pr-1") return Reviews::Said{404, Json{{"error", "Local PR not found."}}};
			return Reviews::Said{200, Json{{"pullRequest", pr}}};
		}
		writes.push_back(path + " " + body.dump());
		if (refuse) return refuse;
		if (path == "/v1/local-prs" ? pr.is_null() : true) {
			++started;
			if (pr.is_null()) pr = Json{{"id", "pr-1"}, {"number", 7}, {"status", "open"}, {"headSha", kHeadA}};
			pr["checkStatus"] = "queued";
			pr["jobId"] = "job-" + std::to_string(started);
			pr["reviewedHeadSha"] = nullptr;
		}
		if (lose > 0) return --lose, std::nullopt;
		return Reviews::Said{202, Json{{"pullRequest", pr}}};
	}
	void end(const std::string& check, const std::string& reviewed = kHeadA) {
		const std::lock_guard lock(mutex);
		pr["checkStatus"] = check;
		pr["reviewedHeadSha"] = reviewed;
	}
	void seed(const std::string& check, const std::string& head = kHeadA) {
		const std::lock_guard lock(mutex);
		pr = Json{{"id", "pr-1"}, {"number", 7}, {"status", "open"}, {"headSha", head}, {"checkStatus", check}, {"jobId", "job-old"}, {"reviewedHeadSha", head}};
	}
	int count() {
		const std::lock_guard lock(mutex);
		return started;
	}
};

struct World {
	ReviewDesk desk{{kWorker}};
	LedgerControl control{desk};
	FakeRevisor revisor;
	std::mutex mutex;
	std::string logs;
	std::unique_ptr<Reviews> reviews;

	void start() {
		using std::chrono::milliseconds;
		reviews.reset();
		reviews = std::make_unique<Reviews>(Reviews::Options{.control = &control, .revisor = [this](const std::string& path, const Json& body) { return revisor.answer(path, body); },
			.log = [this](const std::string& line) {
				const std::lock_guard lock(mutex);
				logs += line + "\n";
			}, .active = milliseconds(5), .idle = milliseconds(5), .longest = milliseconds(20)});
	}
	void until(const std::string& id, const std::string& state) {
		for (int i = 0; i < 2000; ++i) {
			if (desk.state(id) == state) return;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		throw lapilli::test::Failure("the order stayed " + desk.state(id));
	}
	std::string reason(const std::string& id) { return desk.ledger->find(id)->at("reason").get<std::string>(); }
};

} // namespace

LAPILLI_TEST("枝を審査に出し、終わるまで待って、結果を返す") {
	World world;
	const auto id = world.desk.placed(submit_order(kWorker));
	world.start();
	world.until(id, "reviewing");
	world.revisor.end("test_ok");
	world.until(id, "closed");
	LAPILLI_CHECK_EQ(world.desk.outcome(id), std::string("passed"));
	LAPILLI_CHECK_EQ(world.revisor.writes.size(), std::size_t{1});
	const auto sent = Json::parse(world.revisor.writes[0].substr(world.revisor.writes[0].find(' ') + 1));
	LAPILLI_CHECK(sent == Json({{"repository", "Example/Free"}, {"head_ref", "feat/ready"}, {"title", "準備を直す"}, {"body", "## 目的\n直す"}}));
}

LAPILLI_TEST("答えを失っても、やり直しの審査は 1 度しか始めない") {
	for (const char* lost : {"revisor", "begin", "accepted", "close"}) {
		World world;
		world.revisor.seed("action_required");
		if (std::string(lost) == "revisor") world.revisor.lose = 1;
		else world.control.lose[lost] = 1;
		const auto id = world.desk.placed(review_order(kWorker, "pr-1", kHeadA));
		world.start();
		world.until(id, "reviewing");
		world.start();	//子が起動し直しても続く
		world.revisor.end("test_ok");
		world.until(id, "closed");
		LAPILLI_CHECK_EQ(world.desk.outcome(id), std::string("passed"));
		LAPILLI_CHECK_EQ(world.revisor.count(), 1);
	}
}

LAPILLI_TEST("Revisor につながらない間は待ち、つながれば頼む") {
	World world;
	world.revisor.away = 5;
	const auto id = world.desk.placed(submit_order(kWorker));
	world.start();
	world.until(id, "reviewing");
	LAPILLI_CHECK_EQ(world.revisor.count(), 1);
}

LAPILLI_TEST("頼んだ時と head が違う・審査中・閉じた PR は、やり直しを頼まない") {
	const auto refused = [](const std::function<void(FakeRevisor&)>& set) {
		World world;
		set(world.revisor);
		const auto id = world.desk.placed(review_order(kWorker, "pr-1", kHeadA));
		world.start();
		world.until(id, "closed");
		LAPILLI_CHECK_EQ(world.revisor.writes.size(), std::size_t{0});
		LAPILLI_CHECK_EQ(world.desk.outcome(id), std::string("failed"));
		return world.reason(id);
	};
	LAPILLI_CHECK_EQ(refused([](FakeRevisor& at) { at.seed("failed", kHeadB); }), std::string("head_moved"));
	LAPILLI_CHECK_EQ(refused([](FakeRevisor& at) { at.seed("running"); }), std::string("review_in_progress"));
	LAPILLI_CHECK_EQ(refused([](FakeRevisor& at) { at.seed("failed"); at.pr["status"] = "closed"; }), std::string("not_open"));
	LAPILLI_CHECK_EQ(refused([](FakeRevisor&) {}), std::string("not_found"));
}

LAPILLI_TEST("Revisor の断りは、符号だけを返す。文は管制にもログにも出さない") {
	const auto why = [](int status, const Json& body) {
		World world;
		world.revisor.refuse = Reviews::Said{status, body};
		const auto id = world.desk.placed(submit_order(kWorker));
		world.start();
		world.until(id, "closed");
		const auto order = world.desk.ledger->find(id)->dump();
		const std::lock_guard lock(world.mutex);
		LAPILLI_CHECK(order.find("secret-place") == std::string::npos && world.logs.find("secret-place") == std::string::npos);
		return world.reason(id);
	};
	LAPILLI_CHECK_EQ(why(400, Json{{"error", "C:/secret-place is not registered"}, {"code", "REVISOR_REPOSITORY_NOT_FOUND"}}), std::string("REVISOR_REPOSITORY_NOT_FOUND"));
	LAPILLI_CHECK_EQ(why(400, Json{{"error", "C:/secret-place"}, {"code", "secret-place"}}), std::string("revisor_refused"));
	LAPILLI_CHECK_EQ(why(401, Json{{"error", "secret-place"}}), std::string("revisor_unauthorized"));
}

LAPILLI_TEST("審査の途中で head が進んだら、その合格を、頼んだ物の合格にしない") {
	World world;
	const auto id = world.desk.placed(submit_order(kWorker));
	world.start();
	world.until(id, "reviewing");
	{
		const std::lock_guard lock(world.revisor.mutex);
		world.revisor.pr["headSha"] = kHeadB;
		world.revisor.pr["reviewedHeadSha"] = kHeadB;
		world.revisor.pr["checkStatus"] = "test_ok";
	}
	world.until(id, "closed");
	LAPILLI_CHECK_EQ(world.desk.outcome(id), std::string("superseded"));
}
