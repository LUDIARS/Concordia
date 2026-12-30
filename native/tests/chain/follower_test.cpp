// Domain: service-chain
// チェーンの終わりまでを追う部品 (follower)。本物の接続の上で、試験の相手 (fake_revisor.hpp) と動かす。C++ 版だけにある。
#include "chain/follower.hpp"
#include "chain/revisor_contract.hpp"
#include "fake_revisor.hpp"

#include <atomic>
#include <future>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using concordia::test::FakeRevisor;
using lapilli::Json;

namespace {

std::int64_t now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

//一つの操作を別の糸で追う
struct Pursuit {
	StopSwitch stop;
	std::atomic<int> sent{0};	//送った要求の数
	std::future<Followed> ended;

	//patience_ms を過ぎても終わらなければ、margin_ms おきに聞き直す
	Pursuit(const FakeRevisor& fake, celeritas::Node& node, std::int64_t patience_ms = 60'000, std::int64_t margin_ms = 1000) {
		OperationLedger::Operation operation;
		operation.kick = operation.run = shared::random_uuid();
		operation.call = "1.1";
		operation.accept_by = now_ms() + 30'000;
		operation.deadline = now_ms() + patience_ms;
		operation.order = Json{{"localPrId", "lp-1"}, {"ctx", {{"chain", operation.run}, {"call", operation.call}, {"unitLimit", 16}, {"waitMs", operation.wait_ms}}}};
		FollowDeps deps{.peer = node.peer({.service = kRevisorService, .local_name = fake.local_name}),
			.service_auth =
				[this, auth = fake.accepted_auth] {
					++sent;
					return auth;
				},
			.auth_refused = [] {},
			.now_ms = now_ms,
			.advanced = {},
			.stop = &stop,
			.spec = {.operation = kLocalPrMerge.number, .contract_version = kRevisorVersion, .unauthenticated = kRevisorUnauthenticated, .resend_absent = true}};
		ended = std::async(std::launch::async, [operation, margin_ms, deps = std::move(deps)] {
			return follow(operation, true, deps, {.margin_ms = margin_ms, .first_retry_ms = 20, .longest_retry_ms = 100, .give_up_ms = 120'000});
		});
	}
	~Pursuit() {
		stop.stop();
		if (ended.valid()) ended.wait();
	}
	void wait_for_sent(int count) const {
		for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60); sent < count;) {
			LAPILLI_CHECK(std::chrono::steady_clock::now() < end);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
};

} // namespace

LAPILLI_TEST("同じ接続で何百回聞き直しても、前の要求は溜まらず、ほかの待ちを巻き込んで切れない") {
	FakeRevisor fake;
	fake.open();
	const auto node = test::caller_node(fake);
	Pursuit other(fake, *node);
	const auto waiting = fake.order(0);
	Pursuit asking(fake, *node, 1, 1);
	const auto asked = fake.order(1);
	asking.wait_for_sent(400);
	fake.succeed(asked, Json{{"localPrId", "lp-1"}});
	LAPILLI_CHECK(asking.ended.get().end == FollowEnd::finished);
	fake.succeed(waiting, Json{{"localPrId", "lp-2"}});
	LAPILLI_CHECK(other.ended.get().end == FollowEnd::finished);
	LAPILLI_CHECK_EQ(other.sent.load(), 1);
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{2});
}

LAPILLI_TEST("いくつにも分けて運ばれる大きな結果も、そのまま届く") {
	FakeRevisor fake;
	fake.open();
	const auto node = test::caller_node(fake);
	Pursuit pursuit(fake, *node);
	std::string text;
	while (text.size() < 200'000) text += shared::random_uuid();
	fake.succeed(fake.order(0), Json{{"text", text}});
	const auto got = pursuit.ended.get();
	LAPILLI_CHECK(got.end == FollowEnd::finished);
	LAPILLI_CHECK(from_portus(*got.call.data())["text"].get<std::string>() == text);
}

LAPILLI_TEST("相手が計画して止まったら、始め直した後に続きを聞き、二度は頼まない") {
	FakeRevisor fake;
	fake.open();
	const auto node = test::caller_node(fake);
	Pursuit pursuit(fake, *node);
	fake.unit(fake.order(0), "gate");
	fake.close();
	fake.open();
	const auto got = pursuit.ended.get();
	LAPILLI_CHECK(got.end == FollowEnd::finished);
	LAPILLI_CHECK(got.call.root()->error->kind == "interrupted");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
}
