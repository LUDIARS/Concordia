// Domain: service-chain
// マージ・提出・審査のやり直しを Revisor のチェーンとして頼む部品。本物の接続の上で、試験の相手 (fake_revisor.hpp) と動かす。C++ 版だけにある。
#include "chain/revisor_operations.hpp"
#include "fake_revisor.hpp"

#include <future>

using namespace concordia;
using namespace concordia::chain;
using concordia::test::FakeRevisor;
using lapilli::Json;
using pr::MergeFailureReason;
using pr::RevisorSettled;

namespace {

std::int64_t now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::shared_ptr<OperationLedger> new_ledger() {
	auto db = lapilli::sqlite::Database::open(":memory:", {.create = true});
	ensure_operation_ledger_schema(db);
	return std::make_shared<OperationLedger>(std::move(db), now_ms);
}
RevisorOperationsOptions quick() {
	RevisorOperationsOptions out;
	out.timing = {.margin_ms = 300, .first_retry_ms = 20, .longest_retry_ms = 100, .give_up_ms = 1000};
	out.accept_ms = 5000;
	out.merge_wait_ms = 60000;
	return out;
}

//Concordia の側。控えは、次の回へ渡せる
struct Side {
	std::shared_ptr<OperationLedger> ledger;
	std::unique_ptr<celeritas::Node> node;
	std::string auth = "test-service-credential";
	int auth_refused = 0;
	std::mutex mutex;
	std::condition_variable changed;
	std::vector<RevisorSettled> told;
	std::unique_ptr<RevisorOperations> operations;

	explicit Side(const FakeRevisor& fake, std::shared_ptr<OperationLedger> kept = {}, RevisorOperationsOptions options = quick())
		: ledger(kept ? std::move(kept) : new_ledger()), node(test::caller_node(fake)) {
		RevisorOperations::Deps deps{.peer = node->peer({.service = kRevisorService, .local_name = fake.local_name})};
		deps.service_auth = [this] {
			const std::lock_guard lock(mutex);
			return auth;
		};
		deps.auth_refused = [this] {
			const std::lock_guard lock(mutex);
			++auth_refused;
			auth = "test-service-credential";
		};
		deps.ledger = ledger.get();
		deps.now_ms = now_ms;
		deps.new_id = shared::random_uuid;
		deps.settled = [this](const RevisorSettled& settled) {
			{
				const std::lock_guard lock(mutex);
				told.push_back(settled);
			}
			changed.notify_all();
		};
		operations = std::make_unique<RevisorOperations>(options, std::move(deps));
	}
	~Side() {
		operations->stop();
		node->stop();
	}
	RevisorSettled settled(std::size_t index = 0) {
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(changed.wait_for(lock, std::chrono::seconds(60), [&] { return told.size() > index; }));
		return told[index];
	}
	//別の糸で走らせる。試験が途中で失敗しても、終わりを待ち続けない
	template <class T>
	struct Running {
		RevisorOperations& operations;
		std::future<T> result;
		~Running() {
			if (result.valid()) operations.stop();
		}
		T get() { return result.get(); }
	};
	Running<std::string> merge(const std::string& id = "lp-1") {
		return {*operations, std::async(std::launch::async, [this, id]() -> std::string {
			try {
				operations->merge(id, "abc123");
				return "merged";
			} catch (const pr::RevisorWorkContinues&) {
				return "continues";
			} catch (const pr::RevisorMergeError& error) {
				return pr::merge_failure_reason_name(pr::classify_merge_failure(&error).reason);
			}
		})};
	}
};

pr::SubmitLocalPrInput submission() {
	pr::SubmitLocalPrInput out;
	out.repository = "LUDIARS/Example";
	out.title = "題";
	out.body = "本文";
	out.author = "concordia";
	out.session_id = "s-1";
	out.head_ref = "feat/x";
	return out;
}

const Json kAccepted{{"localPrId", "lp-9"}, {"number", 12}, {"headSha", "abc"}, {"baseSha", "def"}, {"prStatus", "open"}, {"checkStatus", "queued"},
	{"reasons", Json::array()}, {"merged", false}};

} // namespace

LAPILLI_TEST("chain revisor: the numbers are the ones Revisor listens on") {
	LAPILLI_CHECK_EQ(kLocalPrSubmit.number, 0x0803);
	LAPILLI_CHECK_EQ(kLocalPrReview.number, 0x0804);
	LAPILLI_CHECK_EQ(kLocalPrMerge.number, 0x0805);
}

LAPILLI_TEST("chain revisor: a merge waits for the real end") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	auto merging = side.merge();
	const auto order = fake.order(0);
	LAPILLI_CHECK_EQ(order.operation, kLocalPrMerge.number);
	LAPILLI_CHECK_EQ(order.params["localPrId"].get<std::string>(), "lp-1");
	LAPILLI_CHECK_EQ(order.params["headSha"].get<std::string>(), "abc123");
	fake.unit(order, "gate");
	fake.succeed(order, Json{{"localPrId", "lp-1"}, {"number", 3}, {"publication", "published"}});
	LAPILLI_CHECK_EQ(merging.get(), "merged");
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.end == RevisorSettled::End::done && settled.merged && settled.waited);
	LAPILLI_CHECK_EQ(settled.local_pr_id, "lp-1");
	LAPILLI_CHECK(side.ledger->open_runs().empty());
}

LAPILLI_TEST("chain revisor: a failed unit is told with the same reason as the HTTP route") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	const std::vector<std::pair<std::string, MergeFailureReason>> cases{{"merge-conflict", MergeFailureReason::conflict},
		{"gate-not-passed", MergeFailureReason::gate_not_passed}, {"stale-review", MergeFailureReason::review_outdated},
		{"security-blocked", MergeFailureReason::security_blocked}, {"push-rejected", MergeFailureReason::publish_failed}};
	for (std::size_t i = 0; i < cases.size(); ++i) {
		auto merging = side.merge();
		const auto order = fake.order(i);
		fake.fail(order, "prepare", cases[i].first);
		LAPILLI_CHECK_EQ(merging.get(), pr::merge_failure_reason_name(cases[i].second));
		LAPILLI_CHECK(side.settled(i).end == RevisorSettled::End::failed);
	}
}

LAPILLI_TEST("chain revisor: an unclear publish is not called a failure") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	auto merging = side.merge();
	fake.fail(fake.order(0), "publish", "connection-lost", portus::UnitEffect::unknown);
	LAPILLI_CHECK_EQ(merging.get(), pr::merge_failure_reason_name(MergeFailureReason::timeout));
	LAPILLI_CHECK(side.settled().end == RevisorSettled::End::unknown);
}

LAPILLI_TEST("chain revisor: a refusal starts nothing and keeps its reason") {
	std::uint16_t refusal = 0;
	FakeRevisor fake;
	fake.check = [&refusal](const Json&) { return celeritas::Refusal{.code = refusal}; };
	fake.open();
	Side side(fake);
	std::size_t asked = 0;
	//名前の無い断り (引数の誤りなど) も、マージは走っていないと言い切る
	for (const auto& [code, reason] : {std::pair{0x080a, MergeFailureReason::already_merged}, std::pair{0x080b, MergeFailureReason::review_outdated},
			 std::pair{0x0802, MergeFailureReason::unauthorized}, std::pair{0x0803, MergeFailureReason::unauthorized}, std::pair{0x0804, MergeFailureReason::unknown}}) {
		refusal = static_cast<std::uint16_t>(code);
		LAPILLI_CHECK_EQ(side.merge().get(), pr::merge_failure_reason_name(reason));
		LAPILLI_CHECK(side.settled(asked++).failure.refused);
	}
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{0});
}

LAPILLI_TEST("chain revisor: a stale credential is taken again once") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	side.auth = "expired";
	auto merging = side.merge();
	fake.succeed(fake.order(0), Json{{"localPrId", "lp-1"}});
	LAPILLI_CHECK_EQ(merging.get(), "merged");
	LAPILLI_CHECK_EQ(side.auth_refused, 1);
}

LAPILLI_TEST("chain revisor: the caller stops waiting, a second press joins, and the end is told later") {
	FakeRevisor fake;
	fake.open();
	auto options = quick();
	options.merge_wait_ms = 100;
	Side side(fake, {}, options);
	LAPILLI_CHECK_EQ(side.merge().get(), "continues");
	LAPILLI_CHECK_EQ(side.merge().get(), "continues");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	fake.succeed(fake.order(0), Json{{"localPrId", "lp-1"}, {"number", 3}});
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.merged && !settled.waited);
	LAPILLI_CHECK(pr::describe_settled(settled).find("マージしました") != std::string::npos);
}

LAPILLI_TEST("chain revisor: a submission answers with its number, and the review is followed to the end") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	Side::Running<pr::LocalPrSummary> submitting{*side.operations, std::async(std::launch::async, [&] { return side.operations->submit(submission()); })};
	const auto order = fake.order(0);
	LAPILLI_CHECK_EQ(order.params["headRef"].get<std::string>(), "feat/x");
	LAPILLI_CHECK_EQ(order.params["sessionId"].get<std::string>(), "s-1");
	fake.data(order, kAccepted);
	fake.unit(order, "accept");
	const auto summary = submitting.get();
	LAPILLI_CHECK_EQ(summary.id, "lp-9");
	LAPILLI_CHECK_EQ(summary.number, 12.0);
	LAPILLI_CHECK_EQ(summary.status, "open");
	LAPILLI_CHECK_EQ(side.ledger->open_runs().size(), std::size_t{1});
	auto done = kAccepted;
	done["checkStatus"] = "passed";
	done["prStatus"] = "merged";
	done["merged"] = true;
	fake.succeed(order, done);
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.what == RevisorSettled::What::review && settled.merged);
	LAPILLI_CHECK_EQ(settled.check_status, "passed");
	LAPILLI_CHECK_EQ(settled.local_pr_id, "lp-9");
	LAPILLI_CHECK_EQ(settled.repository, "LUDIARS/Example");
}

LAPILLI_TEST("chain revisor: a review is asked again and returns when it is taken") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	side.operations->review("lp-9", std::string("s-1"));
	const auto order = fake.order(0);
	LAPILLI_CHECK_EQ(order.operation, kLocalPrReview.number);
	LAPILLI_CHECK_EQ(order.params["localPrId"].get<std::string>(), "lp-9");
}

LAPILLI_TEST("chain revisor: the end of a merge reaches the next run of Concordia") {
	FakeRevisor fake;
	fake.open();
	auto ledger = new_ledger();
	FakeRevisor::Order order;
	{
		Side before(fake, ledger);
		auto merging = before.merge();
		order = fake.order(0);
		before.operations->stop();
		LAPILLI_CHECK_EQ(merging.get(), "continues");
		LAPILLI_CHECK(before.told.empty());
	}
	fake.succeed(order, Json{{"localPrId", "lp-1"}, {"number", 3}});
	Side after(fake, ledger);
	after.operations->resume();
	const auto settled = after.settled();
	LAPILLI_CHECK(settled.merged && !settled.waited);
	LAPILLI_CHECK_EQ(settled.local_pr_id, "lp-1");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	LAPILLI_CHECK(ledger->open_runs().empty());
}

LAPILLI_TEST("chain revisor: a merge cut by a restart of Revisor is unknown, and runs only once") {
	FakeRevisor fake;
	fake.open();
	Side side(fake);
	auto merging = side.merge();
	fake.unit(fake.order(0), "gate");
	fake.close();
	fake.open();
	LAPILLI_CHECK_EQ(merging.get(), pr::merge_failure_reason_name(MergeFailureReason::timeout));
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
}

LAPILLI_TEST("chain revisor: a merge that never reached Revisor is told as not received") {
	FakeRevisor fake;	//開かない
	auto options = quick();
	options.accept_ms = 200;
	Side side(fake, {}, options);
	LAPILLI_CHECK_EQ(side.merge().get(), pr::merge_failure_reason_name(MergeFailureReason::unreachable));
	LAPILLI_CHECK(side.settled().end == RevisorSettled::End::failed);
}
