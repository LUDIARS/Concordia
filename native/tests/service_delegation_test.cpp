// Domain: service-delegation
// ほかのサービスから頼まれた委託の記録と状態 (spec/interface/delegation-service.md)。C++ 版だけにある。
#include "delegation_fixture.hpp"

using namespace concordia;
using namespace concordia::delegation;
using federation::TaskOutcome;
using federation::TaskVerdict;
using test::DelegationWorld;

namespace {

Delegation now_of(DelegationWorld& world, const std::string& id) { return world.desk->find("actio", id).value(); }

} // namespace

LAPILLI_TEST("持ち主が承認するまで台帳には積まれず、承認から終わりまで状態が進む") {
	DelegationWorld world;
	std::vector<std::string> seen;
	world.changed = [&](const Delegation& item) { seen.emplace_back(name_of(item.progress.state)); };
	const auto submitted = world.desk->submit(world.request());
	LAPILLI_CHECK(submitted && submitted->created);
	const auto id = submitted->delegation.id;
	LAPILLI_CHECK(submitted->delegation.progress == Progress{});
	LAPILLI_CHECK_EQ(submitted->delegation.project, std::string("Ac"));
	LAPILLI_CHECK(world.ledger->list().empty());
	//持ち主は、だれが何を頼んだかを見て決める
	const auto proposal = world.proposal(world.proposal_of());
	LAPILLI_CHECK(proposal.at("issuer") == Json("actio") && proposal.at("task_reference") == Json("actio:execution:1"));

	LAPILLI_CHECK(world.approve(world.proposal_of()).launched);
	LAPILLI_CHECK(now_of(world, id).progress.state == State::Queued);
	const auto review = world.claim().value();
	LAPILLI_CHECK(review.brief.find("棚の並びを直してください。") != std::string::npos);
	LAPILLI_CHECK(!review.untrusted_input && review.approval.has_value());
	LAPILLI_CHECK(now_of(world, id).progress.state == State::Running);
	world.verdict(review, TaskVerdict::Proceed, "未着手");
	const auto work = world.claim().value();
	world.now += 1000;
	world.result(work, TaskOutcome::Done, "PR を出した", "https://example.test/pr/1");
	const auto done = now_of(world, id);
	LAPILLI_CHECK(done.progress == (Progress{State::Done, true, std::nullopt, Outcome{"PR を出した", "https://example.test/pr/1"}}));
	LAPILLI_CHECK_EQ(done.updated_at, world.now.load());
	LAPILLI_CHECK(seen == (std::vector<std::string>{"queued", "running", "queued", "running", "done"}));
}

LAPILLI_TEST("同じ鍵の送り直しは同じ委託を返し、中身が違えば断る") {
	DelegationWorld world;
	const auto first = world.desk->submit(world.request()).value();
	const auto again = world.desk->submit(world.request()).value();
	LAPILLI_CHECK(!again.created && again.delegation.id == first.delegation.id);
	auto other = world.request();
	other.body = "別の仕事";
	LAPILLI_CHECK(world.desk->submit(other).error() == Problem::conflict);
	//鍵はサービスごと
	auto elsewhere = world.request();
	elsewhere.service = "praeforma";
	elsewhere.title = "よその仕事";
	const auto theirs = world.desk->submit(elsewhere).value();
	LAPILLI_CHECK(theirs.created && theirs.delegation.id != first.delegation.id);
	LAPILLI_CHECK(!world.desk->find("actio", theirs.delegation.id));
	LAPILLI_CHECK(world.desk->withdraw("actio", theirs.delegation.id, "").error() == Problem::not_found);
	//承認の後も、終わった後も同じ
	world.approve(world.proposal_of());
	LAPILLI_CHECK(world.desk->submit(world.request())->delegation.progress.state == State::Queued);
}

LAPILLI_TEST("登録に無いプロジェクト、空の項目、多すぎる承認待ちは断り、記録を残さない") {
	DelegationWorld world;
	auto unknown = world.request();
	unknown.project = "nowhere";
	LAPILLI_CHECK(world.desk->submit(unknown).error() == Problem::project_unregistered);
	auto blank = world.request();
	blank.title = "  ";
	LAPILLI_CHECK(world.desk->submit(blank).error() == Problem::invalid);
	LAPILLI_CHECK(world.proposal_of().empty());
	for (std::int64_t i = 0; i < kMaxAwaiting; ++i) LAPILLI_CHECK(world.desk->submit(world.request("many-" + std::to_string(i))).has_value());
	LAPILLI_CHECK(world.desk->submit(world.request("one-more")).error() == Problem::busy);
	//ほかのサービスと、もう受けた物の送り直しは止めない
	auto elsewhere = world.request();
	elsewhere.service = "praeforma";
	LAPILLI_CHECK(world.desk->submit(elsewhere).has_value());
	LAPILLI_CHECK(!world.desk->submit(world.request("many-0"))->created);
}

LAPILLI_TEST("持ち主の見送りと期限切れは、作業をせずに終わる") {
	DelegationWorld world;
	const auto first = world.desk->submit(world.request()).value().delegation.id;
	world.proposals->dismiss(world.proposal_of(), nullptr);
	world.desk->sync();
	LAPILLI_CHECK(now_of(world, first).progress == (Progress{State::Dismissed, true, std::nullopt, std::nullopt}));
	auto late = world.request("k-2");
	late.title = "後の仕事";
	const auto second = world.desk->submit(late).value().delegation.id;
	world.now += 8 * proposals::kDayMs;
	LAPILLI_CHECK_EQ(world.proposals->expire(), std::int64_t{1});
	world.desk->sync();
	LAPILLI_CHECK(now_of(world, second).progress.state == State::Expired);
	LAPILLI_CHECK(world.ledger->list().empty());
}

LAPILLI_TEST("取り下げは、受け手に渡すまでできて、何度頼んでも同じ") {
	DelegationWorld world;
	const auto waiting = world.desk->submit(world.request()).value().delegation.id;
	LAPILLI_CHECK(world.desk->withdraw("actio", waiting, "要らなくなった")->withdrawn);
	LAPILLI_CHECK(world.desk->withdraw("actio", waiting, "")->withdrawn);
	LAPILLI_CHECK(now_of(world, waiting).progress.state == State::Withdrawn);
	LAPILLI_CHECK_EQ(world.proposal(world.proposal_of()).at("dismiss_reason"), Json("要らなくなった"));

	auto other = world.request("k-2");
	other.title = "積んだ仕事";
	const auto queued = world.desk->submit(other).value().delegation.id;
	world.approve(world.proposal_of("積んだ仕事"));
	LAPILLI_CHECK(world.desk->withdraw("actio", queued, "")->withdrawn);
	LAPILLI_CHECK(world.ledger->list().empty());

	auto third = world.request("k-3");
	third.title = "渡した仕事";
	const auto leased = world.desk->submit(third).value().delegation.id;
	world.approve(world.proposal_of("渡した仕事"));
	const auto review = world.claim().value();
	const auto refused = world.desk->withdraw("actio", leased, "").value();
	LAPILLI_CHECK(!refused.withdrawn && refused.delegation.progress.state == State::Running);
	//取り下げられなかった委託は、そのまま進む
	world.verdict(review, TaskVerdict::AlreadyDone, "先月の PR で済んでいる");
	LAPILLI_CHECK(now_of(world, leased).progress == (Progress{State::Done, true, "先月の PR で済んでいる", std::nullopt}));
	LAPILLI_CHECK(!world.desk->withdraw("actio", leased, "")->withdrawn);
}

LAPILLI_TEST("承認しても積めなければ承認待ちに戻り、押し直すと 1 件だけ積む") {
	DelegationWorld world;
	const auto id = world.desk->submit(world.request()).value().delegation.id;
	world.ledger_open = false;
	LAPILLI_CHECK(!world.approve(world.proposal_of()).launched);
	const auto held = now_of(world, id).progress;
	LAPILLI_CHECK(held.state == State::AwaitingApproval && !held.final && held.reason == std::optional<std::string>("台帳が使えません"));
	world.ledger_open = true;
	LAPILLI_CHECK(world.approve(world.proposal_of()).launched);
	LAPILLI_CHECK_EQ(world.ledger->list().size(), std::size_t{1});
	//積めなかった委託も取り下げられる
	auto other = world.request("k-2");
	other.title = "もう一つ";
	const auto second = world.desk->submit(other).value().delegation.id;
	world.ledger_open = false;
	world.approve(world.proposal_of("もう一つ"));
	LAPILLI_CHECK(world.desk->withdraw("actio", second, "")->withdrawn);
}

LAPILLI_TEST("精査の断り、人の判断、作業の失敗、引き受け手なしを見分ける") {
	struct Case {
		TaskVerdict verdict;
		std::optional<TaskOutcome> outcome;
		Progress expected;
	};
	const std::vector<Case> cases = {
		{TaskVerdict::Reject, std::nullopt, {State::Rejected, true, "理由", std::nullopt}},
		{TaskVerdict::NeedsHuman, std::nullopt, {State::NeedsHuman, true, "理由", std::nullopt}},
		{TaskVerdict::Proceed, TaskOutcome::Failed, {State::Failed, true, "途中で止まった", Outcome{"途中で止まった", std::nullopt}}},
	};
	for (const auto& item : cases) {
		DelegationWorld world;
		const auto id = world.desk->submit(world.request()).value().delegation.id;
		world.approve(world.proposal_of());
		world.verdict(world.claim().value(), item.verdict, "理由");
		if (item.outcome) world.result(world.claim().value(), *item.outcome, "途中で止まった");
		LAPILLI_CHECK(now_of(world, id).progress == item.expected);
	}
	DelegationWorld world;
	const auto id = world.desk->submit(world.request()).value().delegation.id;
	world.approve(world.proposal_of());
	for (const char* runner : {"runner-a", "runner-b", "runner-c"}) world.result(world.claim(runner).value(), TaskOutcome::Declined, "空きが無い", std::nullopt, runner);
	const auto failed = now_of(world, id).progress;
	LAPILLI_CHECK(failed.state == State::Failed && failed.final && !failed.result);
}

LAPILLI_TEST("返事の途絶えた委託は unknown になり、遅れた結果を受け取るか、7 日で終わる") {
	for (const bool answered : {true, false}) {
		DelegationWorld world;
		const auto id = world.desk->submit(world.request()).value().delegation.id;
		world.approve(world.proposal_of());
		const auto review = world.claim().value();
		world.verdict(review, TaskVerdict::Proceed, "未着手");
		const auto work = world.claim().value();
		world.now += federation::kTaskLeaseMs;
		world.ledger->tick();
		world.desk->sync();
		LAPILLI_CHECK(now_of(world, id).progress.state == State::Unknown && !now_of(world, id).progress.final);
		if (answered) {
			world.result(work, TaskOutcome::Done, "済み");
			LAPILLI_CHECK(now_of(world, id).progress.state == State::Done);
			continue;
		}
		world.now += kUnknownFinalMs - 1;
		world.desk->sync();
		LAPILLI_CHECK(!now_of(world, id).progress.final);
		world.now += 1;
		world.desk->sync();
		LAPILLI_CHECK(now_of(world, id).progress.state == State::Unknown && now_of(world, id).progress.final);
	}
}

LAPILLI_TEST("Concordia が再起動しても、承認待ちも、渡した仕事も続き、二度は積まない") {
	DelegationWorld world;
	const auto id = world.desk->submit(world.request()).value().delegation.id;
	world.restart();
	LAPILLI_CHECK(!world.desk->submit(world.request())->created);
	world.approve(world.proposal_of());
	const auto review = world.claim().value();
	world.restart();
	world.desk->sync();
	LAPILLI_CHECK(now_of(world, id).progress.state == State::Running);
	LAPILLI_CHECK(!world.claim("runner-b"));
	world.verdict(review, TaskVerdict::Proceed, "未着手");
	//作業は、空きを名乗っている方へ渡る
	world.result(world.claim("runner-b").value(), TaskOutcome::Done, "済み", std::nullopt, "runner-b");
	LAPILLI_CHECK(now_of(world, id).progress.state == State::Done);
}

LAPILLI_TEST("積む途中で止まった承認は、積めていれば続け、いなければ押し直せる") {
	DelegationWorld world;
	const auto id = world.desk->submit(world.request()).value().delegation.id;
	const auto proposal = world.proposal_of();
	//承認を書いた直後と、積んだ直後に止まった形を作る
	world.approve(proposal);
	const auto task = world.ledger->list().at(0).task_id;
	world.force_approved(proposal);
	LAPILLI_CHECK_EQ(world.proposals->recover(), std::int64_t{1});
	LAPILLI_CHECK_EQ(world.proposal(proposal).at("launched_session_id"), Json("federation:" + task));
	LAPILLI_CHECK(world.ledger->withdraw(task));
	world.force_approved(proposal);
	LAPILLI_CHECK_EQ(world.proposals->recover(), std::int64_t{1});
	world.desk->sync();
	LAPILLI_CHECK(now_of(world, id).progress.state == State::AwaitingApproval && now_of(world, id).progress.reason.has_value());
	LAPILLI_CHECK_EQ(world.proposals->recover(), std::int64_t{0});
	LAPILLI_CHECK(world.approve(proposal).launched);
	LAPILLI_CHECK_EQ(world.ledger->list().size(), std::size_t{1});
}

LAPILLI_TEST("サービスが決めた機密の段で配る") {
	DelegationWorld world;
	auto input = world.request();
	input.data_class = federation::TaskDataClass::Confidential;
	const auto id = world.desk->submit(input).value().delegation.id;
	world.approve(world.proposal_of());
	LAPILLI_CHECK(!world.claim("runner-a", federation::TaskDataClass::Internal));
	LAPILLI_CHECK(now_of(world, id).progress.state == State::Queued);
	LAPILLI_CHECK(world.claim("runner-b", federation::TaskDataClass::Confidential)->data_class == federation::TaskDataClass::Confidential);
	//ほかの提案の段は決めない
	LAPILLI_CHECK(!world.desk->data_class("agent-request:abc"));
}
