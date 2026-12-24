// Domain: federation
// タスク配布の判断 (TS 版 task-assignment-policy.test.ts と同じ場合)
#include "federation/task_policy.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <functional>

using namespace concordia::federation;

namespace {

AssignableTask base_task() {
	AssignableTask task;
	task.task_id = "t1";
	task.project = "concordia";
	task.provider = "claude";
	task.data_class = TaskDataClass::Internal;
	return task;
}

RunnerCapability runner(const std::function<void(RunnerCapability&)>& change = {}) {
	RunnerCapability r;
	r.runner_id = "r-a";
	r.kind = RunnerKind::Personal;
	r.connected = true;
	r.active = 0;
	r.capacity = 2;
	r.providers = {"claude"};
	r.projects = {"concordia"};
	r.contracts = {TaskContract::Subscription};
	r.data_class_max = TaskDataClass::Confidential;
	if (change) change(r);
	return r;
}

constexpr std::int64_t kNow = 1'000'000;

AssignmentRecord leased() {
	return *grant_lease(new_assignment_record("t1"), {"as-1", "r-a", kNow});
}

} // namespace

LAPILLI_TEST("条件がすべて合うランナーは引き受けられる") {
	LAPILLI_CHECK(!runner_ineligibility(base_task(), runner()));
}

LAPILLI_TEST("合わない条件ごとに最初の理由を返す") {
	const auto reason = [](const std::function<void(RunnerCapability&)>& change) { return runner_ineligibility(base_task(), runner(change)); };
	LAPILLI_CHECK(reason([](auto& r) { r.connected = false; }) == RunnerIneligibleReason::Disconnected);
	LAPILLI_CHECK(reason([](auto& r) { r.active = 2; }) == RunnerIneligibleReason::Full);
	LAPILLI_CHECK(reason([](auto& r) { r.contracts.clear(); }) == RunnerIneligibleReason::Contract);
	LAPILLI_CHECK(reason([](auto& r) { r.providers = {"codex"}; }) == RunnerIneligibleReason::Provider);
	LAPILLI_CHECK(reason([](auto& r) { r.projects = {"other"}; }) == RunnerIneligibleReason::Project);
	LAPILLI_CHECK(reason([](auto& r) { r.data_class_max = TaskDataClass::Public; }) == RunnerIneligibleReason::DataClass);
}

LAPILLI_TEST("未信頼の入力は専用ランナーにだけ渡す (CC-TASK-INV-06)") {
	auto untrusted = base_task();
	untrusted.untrusted_input = true;
	LAPILLI_CHECK(runner_ineligibility(untrusted, runner()) == RunnerIneligibleReason::UntrustedNeedsDedicated);
	LAPILLI_CHECK(!runner_ineligibility(untrusted, runner([](auto& r) {
		r.kind = RunnerKind::OrgDedicated;
		r.contracts = {TaskContract::OrgKey};
	})));
}

LAPILLI_TEST("契約は配り先の種類で決まる: 個人のランナーは個人契約、組織の専用ランナーは組織キー (決定 24)") {
	LAPILLI_CHECK(contract_for(RunnerKind::Personal) == TaskContract::Subscription);
	LAPILLI_CHECK(contract_for(RunnerKind::OrgDedicated) == TaskContract::OrgKey);
	LAPILLI_CHECK_EQ(std::string(name_of(TaskContract::Subscription)), std::string("subscription"));
	LAPILLI_CHECK(parse_contract("subscription") == TaskContract::Subscription);
	//個人のランナーが組織キーだけを申告しても個人契約の仕事は渡さない
	LAPILLI_CHECK(runner_ineligibility(base_task(), runner([](auto& r) { r.contracts = {TaskContract::OrgKey}; })) == RunnerIneligibleReason::Contract);
	//組織の専用ランナーが個人契約だけを申告しても組織キーの仕事は渡さない
	LAPILLI_CHECK(runner_ineligibility(base_task(), runner([](auto& r) { r.kind = RunnerKind::OrgDedicated; })) == RunnerIneligibleReason::Contract);
	LAPILLI_CHECK(!runner_ineligibility(base_task(), runner([](auto& r) {
		r.kind = RunnerKind::OrgDedicated;
		r.contracts = {TaskContract::OrgKey};
	})));
}

LAPILLI_TEST("ランナーの上限を超えるデータ区分は渡さない (CC-TASK-INV-07)") {
	auto task = base_task();
	task.data_class = TaskDataClass::PersonalData;
	LAPILLI_CHECK(runner_ineligibility(task, runner([](auto& r) { r.data_class_max = TaskDataClass::CustomerData; })) == RunnerIneligibleReason::DataClass);
	task.data_class = TaskDataClass::CustomerData;
	LAPILLI_CHECK(!runner_ineligibility(task, runner([](auto& r) { r.data_class_max = TaskDataClass::CustomerData; })));
}

LAPILLI_TEST("引き受け中が少ないランナー、同じなら ID の小さい方を選ぶ (CC-TASK-INV-08)") {
	std::vector<RunnerCapability> runners{
		runner([](auto& r) { r.runner_id = "r-c"; r.active = 1; }),
		runner([](auto& r) { r.runner_id = "r-b"; }),
		runner([](auto& r) { r.runner_id = "r-a"; }),
		runner([](auto& r) { r.runner_id = "r-0"; r.connected = false; }),
	};
	LAPILLI_CHECK_EQ(select_runner(base_task(), runners)->runner_id, std::string("r-a"));
	std::reverse(runners.begin(), runners.end());
	LAPILLI_CHECK_EQ(select_runner(base_task(), runners)->runner_id, std::string("r-a"));
	LAPILLI_CHECK(!select_runner(base_task(), {runner([](auto& r) { r.contracts.clear(); })}));
	LAPILLI_CHECK(!select_runner(base_task(), {}));
}

LAPILLI_TEST("貸出は待ち行列からだけ、回数を数える") {
	const auto record = leased();
	LAPILLI_CHECK(record.state == AssignmentState::Leased);
	LAPILLI_CHECK_EQ(*record.assignment_id, std::string("as-1"));
	LAPILLI_CHECK_EQ(*record.lease_expires_at, kNow + kTaskLeaseMs);
	LAPILLI_CHECK_EQ(record.attempts, 1);
	LAPILLI_CHECK(!grant_lease(record, {"as-2", "r-b", kNow}));
}

LAPILLI_TEST("延長は期限内の持ち主だけ") {
	const auto record = leased();
	LAPILLI_CHECK_EQ(*renew_lease(record, {"as-1", "r-a", kNow + 10})->lease_expires_at, kNow + 10 + kTaskLeaseMs);
	LAPILLI_CHECK(!renew_lease(record, {"as-1", "r-b", kNow + 10}));
	LAPILLI_CHECK(!renew_lease(record, {"as-x", "r-a", kNow + 10}));
	LAPILLI_CHECK(!renew_lease(record, {"as-1", "r-a", kNow + kTaskLeaseMs}));
}

LAPILLI_TEST("持ち主の結果を受け付け、再送は重複、別人は not-holder") {
	const auto done = ResultInput::of(TaskOutcome::Done);
	const auto first = decide_result(leased(), "as-1", "r-a", kNow + 10, done);
	LAPILLI_CHECK(first.accepted && !first.duplicate);
	LAPILLI_CHECK(first.next->state == AssignmentState::Done);
	const auto resend = decide_result(*first.next, "as-1", "r-a", kNow + 20, done);
	LAPILLI_CHECK(resend.accepted && resend.duplicate && !resend.next);
	const auto impostor = decide_result(*first.next, "as-1", "r-b", kNow + 20, done);
	LAPILLI_CHECK(!impostor.accepted && impostor.reason == ResultRejectReason::NotHolder);
}

LAPILLI_TEST("別のランナー・別の貸出の結果は受け付けない。期限の後は、渡し直していなければ、終わったか失敗したかだけを受け付ける") {
	const auto record = leased();
	const auto done = ResultInput::of(TaskOutcome::Done);
	LAPILLI_CHECK(decide_result(record, "as-1", "r-b", kNow, done).reason == ResultRejectReason::NotHolder);
	LAPILLI_CHECK(decide_result(record, "as-9", "r-a", kNow, done).reason == ResultRejectReason::UnknownAssignment);
	const auto expired = expire_lease(record, kNow + kTaskLeaseMs);
	for (const auto& late : {record, expired}) {
		const auto decision = decide_result(late, "as-1", "r-a", kNow + kTaskLeaseMs, done);
		LAPILLI_CHECK(decision.accepted && decision.next->state == AssignmentState::Done && !decision.next->result_unknown);
		LAPILLI_CHECK(decide_result(late, "as-1", "r-b", kNow + kTaskLeaseMs, done).reason == ResultRejectReason::NotHolder);
		//続きの作業が始まる答えは、期限の後には受けない
		LAPILLI_CHECK(decide_result(late, "as-1", "r-a", kNow + kTaskLeaseMs, ResultInput::of(TaskVerdict::Proceed)).reason == ResultRejectReason::Expired);
		LAPILLI_CHECK(decide_result(late, "as-1", "r-a", kNow + kTaskLeaseMs, ResultInput::of(TaskOutcome::Declined)).reason == ResultRejectReason::Expired);
	}
}

LAPILLI_TEST("精査の結果を規則で次の状態にする") {
	const std::vector<std::pair<TaskVerdict, AssignmentState>> cases{
		{TaskVerdict::Proceed, AssignmentState::Queued},
		{TaskVerdict::AlreadyDone, AssignmentState::Done},
		{TaskVerdict::NeedsHuman, AssignmentState::NeedsHuman},
		{TaskVerdict::Reject, AssignmentState::Rejected},
	};
	for (const auto& [verdict, state] : cases) {
		const auto decision = decide_result(leased(), "as-1", "r-a", kNow, ResultInput::of(verdict));
		LAPILLI_CHECK(decision.accepted && decision.next && decision.next->state == state);
	}
	LAPILLI_CHECK_EQ(decide_result(leased(), "as-1", "r-a", kNow, ResultInput::of(TaskVerdict::Proceed)).next->attempts, 0);
}

LAPILLI_TEST("期限が切れた貸出は渡し直さず、結果が不明なまま人へ返す") {
	const auto expired = expire_lease(leased(), kNow + kTaskLeaseMs);
	LAPILLI_CHECK(expired.state == AssignmentState::NeedsHuman && expired.result_unknown && !expired.lease_expires_at);
	LAPILLI_CHECK(!grant_lease(expired, {"as-2", "r-b", kNow + kTaskLeaseMs}));
	LAPILLI_CHECK(!renew_lease(expired, {"as-1", "r-a", kNow + kTaskLeaseMs}));
	LAPILLI_CHECK(return_undelivered(expired) == expired);
}

LAPILLI_TEST("届かなかった貸出と断りは待ち行列へ戻し、上限回数で失敗にする") {
	auto record = new_assignment_record("t1");
	for (int attempt = 1; attempt <= kTaskMaxAttempts; ++attempt) {
		const auto granted = grant_lease(record, {"as-" + std::to_string(attempt), "r-a", kNow});
		LAPILLI_CHECK(granted.has_value());
		record = return_undelivered(*granted);
		LAPILLI_CHECK(record.state == (attempt < kTaskMaxAttempts ? AssignmentState::Queued : AssignmentState::Failed));
		LAPILLI_CHECK(!record.lease_expires_at);
	}
	const auto declined = decide_result(leased(), "as-1", "r-a", kNow, ResultInput::of(TaskOutcome::Declined));
	LAPILLI_CHECK(declined.next->state == AssignmentState::Queued);
}

LAPILLI_TEST("期限内の貸出は見回りで変えない") {
	const auto record = leased();
	LAPILLI_CHECK(expire_lease(record, kNow + kTaskLeaseMs - 1) == record);
}
