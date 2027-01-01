// Domain: federation
// 管制のタスク台帳 (TS 版 task-ledger.test.ts と同じ場合)
#include "federation/task_ledger.hpp"
#include "federation/task_store.hpp"

#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <filesystem>
#include <memory>
#include <stdexcept>

using namespace concordia::federation;

namespace {

struct Sent {
	std::string runner_id;
	Frame frame;
};

struct Setup {
	std::vector<Sent> sent;
	std::int64_t clock = 1'000'000;
	int counter = 0;
	std::function<bool(const std::string&)> dedicated;
	bool send_ok = true;
	TaskLedger ledger;

	explicit Setup(std::function<bool(const std::string&)> is_dedicated = {}, bool can_send = true)
		: dedicated(std::move(is_dedicated)), send_ok(can_send), ledger(deps()) {}

	TaskLedgerDeps deps() {
		TaskLedgerDeps d;
		d.send = [this](const std::string& runner_id, const Frame& frame) {
			sent.push_back({runner_id, frame});
			return send_ok;
		};
		d.is_dedicated_runner = [this](const std::string& id) { return dedicated && dedicated(id); };
		d.now = [this] { return clock; };
		d.new_id = [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++counter); };
		return d;
	}
	std::vector<Sent> take() { return std::exchange(sent, {}); }
	void advance(std::int64_t ms) { clock += ms; }
};

TaskClaimFrame claim(const std::function<void(TaskCapabilities&)>& change = {}, int capacity = 1, std::string request_id = "c-1") {
	TaskClaimFrame f;
	f.request_id = std::move(request_id);
	f.capacity = capacity;
	f.capabilities = {RunnerKind::Personal, {"claude"}, {"concordia"}, {TaskContract::Subscription}, TaskDataClass::Internal};
	if (change) change(f.capabilities);
	return f;
}

SubmitTaskInput task(TaskStage stage = TaskStage::Review) {
	return {"concordia", "claude", TaskDataClass::Internal, false, "README を確認する", stage};
}

struct Assigned {
	std::string runner_id;
	TaskAssignment assignment;
};

std::vector<Assigned> assignments(const std::vector<Sent>& sent) {
	std::vector<Assigned> out;
	for (const auto& s : sent) {
		if (const auto* f = std::get_if<TaskAssignFrame>(&s.frame)) {
			for (const auto& a : f->assignments) out.push_back({s.runner_id, a});
		}
	}
	return out;
}

const TaskResultAckFrame* ack_of(const std::vector<Sent>& sent) {
	for (const auto& s : sent) {
		if (const auto* f = std::get_if<TaskResultAckFrame>(&s.frame)) return f;
	}
	return nullptr;
}

TaskResultFrame result(const std::string& assignment_id, TaskOutcome outcome, std::string summary) {
	return TaskResultFrame{assignment_id, outcome, std::move(summary), std::nullopt, std::nullopt};
}

} // namespace

LAPILLI_TEST("claim で待ち行列のタスクを精査の段として貸し出す (CC-TASK-S1)") {
	Setup t;
	const auto view = t.ledger.submit(task());
	LAPILLI_CHECK(view.state == AssignmentState::Queued);
	t.ledger.handle_frame("runner-a", claim());
	const auto assigned = assignments(t.take());
	LAPILLI_CHECK_EQ(assigned.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(assigned[0].runner_id, std::string("runner-a"));
	LAPILLI_CHECK_EQ(assigned[0].assignment.task_id, view.task_id);
	LAPILLI_CHECK(assigned[0].assignment.stage == TaskStage::Review);
	LAPILLI_CHECK_EQ(assigned[0].assignment.brief, std::string("README を確認する"));
	LAPILLI_CHECK(t.ledger.get(view.task_id)->state == AssignmentState::Leased);
}

LAPILLI_TEST("配るものが無い claim には空の task-assign で応える") {
	Setup t;
	t.ledger.handle_frame("runner-a", claim());
	const auto sent = t.take();
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(serialize_frame(sent[0].frame), std::string(R"({"v":1,"type":"task-assign","request_id":"c-1","assignments":[]})"));
}

LAPILLI_TEST("後から登録したタスクは接続中のランナーへすぐ配る") {
	Setup t;
	t.ledger.handle_frame("runner-a", claim());
	t.take();
	t.ledger.submit(task());
	LAPILLI_CHECK_EQ(assignments(t.take()).size(), std::size_t{1});
}

LAPILLI_TEST("精査が proceed なら作業の段として配り直し、作業の結果で完了する (CC-TASK-S2 / S4)") {
	Setup t;
	const auto view = t.ledger.submit(task());
	t.ledger.handle_frame("runner-a", claim({}, 2));
	const auto review = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-a", TaskVerdictFrame{review.assignment_id, TaskVerdict::Proceed, "未着手"});
	const auto after_verdict = t.take();
	LAPILLI_CHECK(ack_of(after_verdict) && ack_of(after_verdict)->accepted);
	const auto work = assignments(after_verdict).at(0).assignment;
	LAPILLI_CHECK(work.stage == TaskStage::Work);
	LAPILLI_CHECK_EQ(work.task_id, view.task_id);
	LAPILLI_CHECK(work.assignment_id != review.assignment_id);
	t.ledger.handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "確認した"));
	const auto sent = t.take();
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(serialize_frame(sent[0].frame), R"({"v":1,"type":"task-result-ack","assignment_id":")" + work.assignment_id + R"(","accepted":true})");
	const auto done = *t.ledger.get(view.task_id);
	LAPILLI_CHECK(done.state == AssignmentState::Done && done.stage == TaskStage::Work);
	LAPILLI_CHECK_EQ(done.result->summary, std::string("確認した"));
	LAPILLI_CHECK_EQ(done.verdict->verdict, std::string("proceed"));
}

LAPILLI_TEST("結果の再送は重複として受け付け、台帳を変えない (CC-TASK-INV-04)") {
	Setup t;
	const auto view = t.ledger.submit(task(TaskStage::Work));
	t.ledger.handle_frame("runner-a", claim());
	const auto work = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "1 回目"));
	t.take();
	t.ledger.handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "2 回目"));
	const auto sent = t.take();
	LAPILLI_CHECK(ack_of(sent)->accepted && ack_of(sent)->reason == std::optional<std::string>("duplicate"));
	LAPILLI_CHECK_EQ(t.ledger.get(view.task_id)->result->summary, std::string("1 回目"));
}

LAPILLI_TEST("持ち主でないランナーの結果は受け付けない (CC-TASK-INV-03)") {
	Setup t;
	t.ledger.submit(task(TaskStage::Work));
	t.ledger.handle_frame("runner-a", claim());
	const auto work = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-b", result(work.assignment_id, TaskOutcome::Done, "x"));
	const auto sent = t.take();
	LAPILLI_CHECK_EQ(sent.at(0).runner_id, std::string("runner-b"));
	LAPILLI_CHECK_EQ(serialize_frame(sent.at(0).frame),
		R"({"v":1,"type":"task-result-ack","assignment_id":")" + work.assignment_id + R"(","accepted":false,"reason":"not-holder"})");
}

LAPILLI_TEST("延長は持ち主・期限内だけ。期限切れは結果不明で人へ返り、古い貸出の延長は null (CC-TASK-S3 / INV-05)") {
	Setup t;
	const auto view = t.ledger.submit(task(TaskStage::Work));
	t.ledger.handle_frame("runner-a", claim());
	const auto work = assignments(t.take()).at(0).assignment;
	t.advance(kTaskLeaseMs - 1);
	t.ledger.handle_frame("runner-a", TaskHeartbeatFrame{{work.assignment_id}});
	const auto lease = std::get<TaskLeaseFrame>(t.take().at(0).frame);
	LAPILLI_CHECK(lease.leases.at(0).lease_expires_at.has_value());
	t.advance(kTaskLeaseMs);
	t.ledger.detach("runner-a");
	t.ledger.tick();
	LAPILLI_CHECK(t.ledger.get(view.task_id)->state == AssignmentState::NeedsHuman);
	t.ledger.handle_frame("runner-a", TaskHeartbeatFrame{{work.assignment_id}});
	bool found = false;
	for (const auto& s : t.take()) {
		if (std::holds_alternative<TaskLeaseFrame>(s.frame)) {
			found = true;
			LAPILLI_CHECK_EQ(serialize_frame(s.frame),
				R"({"v":1,"type":"task-lease","leases":[{"assignment_id":")" + work.assignment_id + R"(","lease_expires_at":null}]})");
		}
	}
	LAPILLI_CHECK(found);
}

LAPILLI_TEST("承認の印は、精査の段にも作業の段にも、渡し直しにも付ける") {
	Setup t;
	auto input = task();
	input.approval = TaskApproval{"card-1", ApprovalScope::Cost, "承認", "owner-1", 5};
	const auto view = t.ledger.submit(input);
	(void)t.ledger.submit(task(TaskStage::Work));
	t.ledger.handle_frame("runner-a", claim({}, 3));
	const auto first = assignments(t.take());
	LAPILLI_CHECK(first.at(0).assignment.approval == input.approval);
	LAPILLI_CHECK(!first.at(1).assignment.approval);
	t.ledger.handle_frame("runner-a", TaskVerdictFrame{first[0].assignment.assignment_id, TaskVerdict::Proceed, "未着手"});
	const auto work = assignments(t.take()).at(0).assignment;
	LAPILLI_CHECK(work.stage == TaskStage::Work && work.approval == input.approval);
	t.ledger.handle_frame("runner-b", claim({}, 1, "c-b"));
	t.take();
	t.ledger.handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Declined, "枠なし"));
	LAPILLI_CHECK(assignments(t.take()).at(0).assignment.approval == input.approval);
	LAPILLI_CHECK(t.ledger.get(view.task_id)->approval == input.approval);
}

LAPILLI_TEST("台帳から下げられるのは、誰も手を付けていない待ちの作業だけ") {
	Setup t;
	const auto id = t.ledger.submit(task(TaskStage::Work)).task_id;
	const auto other = t.ledger.submit(task(TaskStage::Work)).task_id;
	LAPILLI_CHECK(!t.ledger.withdraw("none"));
	LAPILLI_CHECK(t.ledger.withdraw(other));
	LAPILLI_CHECK(!t.ledger.get(other));
	t.ledger.handle_frame("runner-a", claim());
	const auto first = assignments(t.take()).at(0).assignment;
	LAPILLI_CHECK(!t.ledger.withdraw(id));	//作業中
	t.advance(kTaskLeaseMs);
	t.ledger.detach("runner-a");
	t.ledger.tick();
	LAPILLI_CHECK(t.ledger.get(id)->state == AssignmentState::NeedsHuman);
	LAPILLI_CHECK(!t.ledger.withdraw(id));	//期限が切れただけでは、止まったと分からない
	LAPILLI_CHECK(first.task_id == id);
	const auto next = t.ledger.submit(task(TaskStage::Work)).task_id;
	t.ledger.handle_frame("runner-b", claim({}, 1, "c-b"));
	const auto second = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-b", result(second.assignment_id, TaskOutcome::Declined, "枠なし"));
	LAPILLI_CHECK(t.ledger.withdraw(next));	//最後に受けた相手が断った
	LAPILLI_CHECK_EQ(t.ledger.list().size(), std::size_t{1});

	t.ledger.handle_frame("runner-b", claim({}, 1, "c-b"));
	t.send_ok = false;
	const auto unsent = t.ledger.submit(task(TaskStage::Work)).task_id;
	LAPILLI_CHECK(t.ledger.get(unsent)->state == AssignmentState::Queued && t.ledger.get(unsent)->attempts == 1);
	LAPILLI_CHECK(t.ledger.withdraw(unsent));	//送れずに戻った物は、だれも始めていない
}

LAPILLI_TEST("期限が切れた作業を、別のランナーへ渡さない。後から届いた結果は記録する") {
	for (const auto stage : {TaskStage::Review, TaskStage::Work}) {
		Setup t;
		const auto id = t.ledger.submit(task(stage)).task_id;
		t.ledger.handle_frame("runner-a", claim());
		const auto first = assignments(t.take()).at(0).assignment;
		t.ledger.handle_frame("runner-b", claim({}, 1, "c-b"));
		t.take();
		t.advance(kTaskLeaseMs);
		t.ledger.detach("runner-a");
		t.ledger.tick();
		t.ledger.handle_frame("runner-b", claim({}, 1, "c-b2"));
		LAPILLI_CHECK(assignments(t.take()).empty());
		const auto view = *t.ledger.get(id);
		LAPILLI_CHECK(view.state == AssignmentState::NeedsHuman && view.result_unknown);
		LAPILLI_CHECK_EQ(view.result->outcome, std::string("unknown"));
		LAPILLI_CHECK(view.result->summary.find("自動では渡し直しません") != std::string::npos);
		if (stage == TaskStage::Review) continue;
		t.ledger.handle_frame("runner-a", result(first.assignment_id, TaskOutcome::Done, "終わっていた"));
		LAPILLI_CHECK(ack_of(t.take())->accepted);
		const auto settled = *t.ledger.get(id);
		LAPILLI_CHECK(settled.state == AssignmentState::Done && !settled.result_unknown);
		LAPILLI_CHECK_EQ(settled.result->summary, std::string("終わっていた"));
	}
}

LAPILLI_TEST("受け手が読めない長さの依頼文は配らず、失敗として返す") {
	Setup t;
	auto input = task(TaskStage::Work);
	input.brief = std::string(kBriefMaxChars + 1, 'x');
	const auto refused = t.ledger.submit(input);
	LAPILLI_CHECK(refused.state == AssignmentState::Failed && refused.result->summary.find("作業を始めていません") != std::string::npos);
	input.brief = std::string(kBriefMaxChars, 'x');
	(void)t.ledger.submit(input);
	t.ledger.handle_frame("runner-a", claim({}, 2));
	LAPILLI_CHECK_EQ(assignments(t.take()).size(), std::size_t{1});
}

LAPILLI_TEST("作業の段への精査の判定は受けない。渡した回数も段も変わらない") {
	Setup t;
	const auto id = t.ledger.submit(task(TaskStage::Work)).task_id;
	t.ledger.handle_frame("runner-a", claim());
	const auto work = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-a", TaskVerdictFrame{work.assignment_id, TaskVerdict::Proceed, "段が違う"});
	auto sent = t.take();
	LAPILLI_CHECK(!ack_of(sent)->accepted && assignments(sent).empty());
	LAPILLI_CHECK(t.ledger.get(id)->state == AssignmentState::Leased && t.ledger.get(id)->attempts == 1);
	t.ledger.handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "済み"));
	LAPILLI_CHECK(ack_of(t.take())->accepted);
}

LAPILLI_TEST("断ったランナーには渡し直さず、別のランナーへ回す") {
	Setup t;
	const auto view = t.ledger.submit(task(TaskStage::Work));
	t.ledger.handle_frame("runner-a", claim());
	const auto first = assignments(t.take()).at(0).assignment;
	t.ledger.handle_frame("runner-b", claim({}, 1, "c-b"));
	t.take();
	t.ledger.handle_frame("runner-a", result(first.assignment_id, TaskOutcome::Declined, "キー未保持"));
	const auto second = assignments(t.take()).at(0);
	LAPILLI_CHECK_EQ(second.runner_id, std::string("runner-b"));
	LAPILLI_CHECK_EQ(second.assignment.task_id, view.task_id);
	const std::vector<std::string> declined{"runner-a"};
	LAPILLI_CHECK(t.ledger.get(view.task_id)->declined_by == declined);
}

LAPILLI_TEST("期限が切れた作業は、何度申告が来ても配り直さない") {
	Setup t;
	const auto view = t.ledger.submit(task(TaskStage::Work));
	for (int i = 0; i < kTaskMaxAttempts; ++i) {
		t.ledger.handle_frame("runner-a", claim({}, 1, "c-" + std::to_string(i)));
		t.take();
		t.advance(kTaskLeaseMs + 1);
		t.ledger.tick();
	}
	LAPILLI_CHECK(t.ledger.get(view.task_id)->state == AssignmentState::NeedsHuman);
	LAPILLI_CHECK_EQ(t.ledger.get(view.task_id)->attempts, 1);
}

LAPILLI_TEST("未信頼の入力は管制が専用と登録したランナーだけに渡す (CC-TASK-INV-06)") {
	Setup t([](const std::string& id) { return id == "org-runner"; });
	auto input = task();
	input.untrusted_input = true;
	const auto view = t.ledger.submit(input);
	t.ledger.handle_frame("self-declared", claim([](auto& c) { c.runner_kind = RunnerKind::OrgDedicated; }, 1, "c-s"));
	LAPILLI_CHECK(assignments(t.take()).empty());
	const auto runners = t.ledger.runners();
	LAPILLI_CHECK(runners.at(0).kind == RunnerKind::Personal && runners.at(0).declared_kind == RunnerKind::OrgDedicated);
	const std::vector<PendingReason> expected{{"self-declared", "untrusted-needs-dedicated"}};
	LAPILLI_CHECK(t.ledger.pending_reasons(*t.ledger.get(view.task_id)) == expected);
	t.ledger.handle_frame("org-runner", claim([](auto& c) {
		c.runner_kind = RunnerKind::OrgDedicated;
		c.contracts = {TaskContract::OrgKey};
	}, 1, "c-o"));
	const auto assigned = assignments(t.take());
	LAPILLI_CHECK_EQ(assigned.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(assigned[0].runner_id, std::string("org-runner"));
	LAPILLI_CHECK(assigned[0].assignment.contract == TaskContract::OrgKey);
}

LAPILLI_TEST("データ区分がランナーの上限を超えるタスクは渡さない (CC-TASK-INV-07)") {
	Setup t;
	auto input = task();
	input.data_class = TaskDataClass::Confidential;
	t.ledger.submit(input);
	t.ledger.handle_frame("runner-a", claim([](auto& c) { c.data_class_max = TaskDataClass::Internal; }));
	LAPILLI_CHECK(assignments(t.take()).empty());
}

LAPILLI_TEST("配り先の種類が求める契約を申告しないランナーには渡さない (CC-TASK-INV-02、決定 24)") {
	Setup t;
	t.ledger.submit(task());
	t.ledger.handle_frame("runner-a", claim([](auto& c) { c.contracts.clear(); }));
	LAPILLI_CHECK(assignments(t.take()).empty());
	//個人のランナーが組織キーだけを申告しても渡さない (Nexus へ配るのは個人契約)
	t.ledger.handle_frame("runner-b", claim([](auto& c) { c.contracts = {TaskContract::OrgKey}; }, 1, "c-b"));
	LAPILLI_CHECK(assignments(t.take()).empty());
}

LAPILLI_TEST("個人のランナーへの貸出は個人契約 (subscription) で出す (決定 24)") {
	Setup t;
	t.ledger.submit(task());
	t.ledger.handle_frame("runner-a", claim());
	const auto assigned = assignments(t.take());
	LAPILLI_CHECK_EQ(assigned.size(), std::size_t{1});
	LAPILLI_CHECK(assigned[0].assignment.contract == TaskContract::Subscription);
}

LAPILLI_TEST("送れなかった貸出はすぐ待ち行列へ戻し、ランナーを未接続にする") {
	Setup t({}, false);
	const auto view = t.ledger.submit(task());
	t.ledger.handle_frame("runner-a", claim());
	LAPILLI_CHECK(t.ledger.get(view.task_id)->state == AssignmentState::Queued);
	LAPILLI_CHECK(!t.ledger.runners().at(0).connected);
}

LAPILLI_TEST("精査の結果と行き違った claim では、すぐ配り直した分を空きから引く") {
	Setup t;
	const auto first = t.ledger.submit(task());
	t.ledger.handle_frame("runner-a", claim({}, 2));
	const auto review = assignments(t.take()).at(0).assignment.assignment_id;
	t.advance(60'000);
	t.ledger.handle_frame("runner-a", TaskHeartbeatFrame{{review}});
	//ランナーは精査を終え、空き 2 と申告する。結果を見た管制は、申告より先に同じ作業を作業の段として配っている
	t.ledger.handle_frame("runner-a", TaskVerdictFrame{review, TaskVerdict::Proceed, "ok"});
	t.take();
	t.ledger.handle_frame("runner-a", claim({}, 2, "c-2"));
	LAPILLI_CHECK(t.ledger.get(first.task_id)->state == AssignmentState::Leased);
	const auto second = t.ledger.submit(task());
	const auto third = t.ledger.submit(task());
	LAPILLI_CHECK(t.ledger.get(second.task_id)->state == AssignmentState::Leased);
	LAPILLI_CHECK(t.ledger.get(third.task_id)->state == AssignmentState::Queued);	//3 件目は満杯で断られ、二度と行かなくなる
	//受け取った後の申告は、そのまま信じる
	std::vector<std::string> held;
	for (const auto& sent : assignments(t.take())) held.push_back(sent.assignment.assignment_id);
	t.advance(20'000);
	t.ledger.handle_frame("runner-a", claim({}, 1, "c-3"));
	LAPILLI_CHECK(t.ledger.get(third.task_id)->state == AssignmentState::Leased);
}

LAPILLI_TEST("個人情報の作業は、承認の印が無ければ個人のランナーへ渡さない") {
	const auto personal = [](TaskCapabilities& c) {
		c.data_class_max = TaskDataClass::PersonalData;
		c.contracts = {TaskContract::Subscription, TaskContract::OrgKey};
		c.runner_kind = RunnerKind::OrgDedicated;
	};
	Setup t([](const std::string& id) { return id == "dedicated"; });
	auto input = task();
	input.data_class = TaskDataClass::PersonalData;
	t.ledger.handle_frame("nexus", claim(personal, 2));
	const auto bare = t.ledger.submit(input);
	LAPILLI_CHECK(bare.state == AssignmentState::Queued);
	const std::vector<PendingReason> expected{{"nexus", "approval-required"}};
	LAPILLI_CHECK(t.ledger.pending_reasons(bare) == expected);
	//断られた扱いにはならず、専用ランナーが来れば渡る
	LAPILLI_CHECK(bare.declined_by.empty());
	input.approval = TaskApproval{"card-1", ApprovalScope::Data, "よい", "owner-1", 1};
	LAPILLI_CHECK(t.ledger.submit(input).state == AssignmentState::Leased);
	t.ledger.handle_frame("dedicated", claim(personal, 1));
	LAPILLI_CHECK_EQ(t.ledger.get(bare.task_id)->runner_id.value_or(""), std::string("dedicated"));
}

// ---- DB に残す分 (C++ 版だけ) ----

namespace {

//同じ DB の上で台帳を作り直す (管制の再起動)
struct Kept {
	TaskStore store{lapilli::sqlite::Database::open(":memory:", {.create = true})};
	std::vector<Sent> sent;
	std::vector<std::string> changed;
	std::int64_t clock = 1'000'000;
	int counter = 0;
	bool writable = true;
	std::unique_ptr<TaskLedger> ledger;

	Kept() { restart(); }
	void restart() {
		TaskLedgerDeps d;
		d.send = [this](const std::string& runner_id, const Frame& frame) {
			sent.push_back({runner_id, frame});
			return true;
		};
		d.now = [this] { return clock; };
		d.new_id = [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++counter); };
		d.save = [this](const std::vector<const LedgerTask*>& tasks) {
			if (!writable) throw std::runtime_error("disk full");
			store.save(tasks);
		};
		d.forget = [this](const std::vector<std::string>& ids) { store.forget(ids); };
		d.saved = store.load({});
		ledger = std::make_unique<TaskLedger>(std::move(d));
		ledger->observe_changes([this](const std::string& id) { changed.push_back(id); });
	}
	std::vector<Sent> take() { return std::exchange(sent, {}); }
	TaskAssignment lease(TaskStage stage = TaskStage::Work) {
		ledger->submit(task(stage));
		ledger->handle_frame("runner-a", claim());
		return assignments(take()).at(0).assignment;
	}
};

} // namespace

LAPILLI_TEST("待っていたタスクは、管制が再起動しても待ち続けて、配られる") {
	Kept t;
	auto input = task();
	input.origin = "test:1";
	input.approval = TaskApproval{"card-1", ApprovalScope::Data, "渡してよい", "owner", 5};
	const auto view = t.ledger->submit(input);
	t.restart();
	LAPILLI_CHECK(t.ledger->get(view.task_id)->state == AssignmentState::Queued);
	LAPILLI_CHECK_EQ(t.ledger->find("test:1")->task_id, view.task_id);
	t.ledger->handle_frame("runner-a", claim());
	const auto assigned = assignments(t.take()).at(0).assignment;
	LAPILLI_CHECK_EQ(assigned.brief, std::string("README を確認する"));
	LAPILLI_CHECK(assigned.approval == input.approval);
	LAPILLI_CHECK(assigned.data_class == TaskDataClass::Internal && assigned.stage == TaskStage::Review);
}

LAPILLI_TEST("渡したタスクは、管制が再起動しても持ち主の物のままで、二度は配らない") {
	Kept t;
	const auto work = t.lease();
	t.clock += kTaskLeaseMs * 10;	//長く止まっていた
	t.restart();
	t.ledger->tick();
	LAPILLI_CHECK(t.ledger->get(work.task_id)->state == AssignmentState::Leased);
	//ほかのランナーが来ても渡さない
	t.ledger->handle_frame("runner-b", claim());
	LAPILLI_CHECK(assignments(t.take()).empty());
	//持ち主はつなぎ直して、延ばして、結果を返せる
	t.ledger->handle_frame("runner-a", TaskHeartbeatFrame{{work.assignment_id}});
	const auto beat = t.take();
	LAPILLI_CHECK(std::get<TaskLeaseFrame>(beat.at(0).frame).leases.at(0).lease_expires_at.has_value());
	t.ledger->handle_frame("runner-a", TaskResultFrame{work.assignment_id, TaskOutcome::Done, "済み", "https://example.test/pr/1", TaskUsage{3, 4}});
	LAPILLI_CHECK(ack_of(t.take())->accepted);
	t.restart();
	const auto done = *t.ledger->get(work.task_id);
	LAPILLI_CHECK(done.state == AssignmentState::Done);
	LAPILLI_CHECK(done.result == TaskResultView({"done", "済み", "https://example.test/pr/1", TaskUsage{3, 4}}));
	//結果の送り直しは、再起動の後でも重複として受け取る
	t.ledger->handle_frame("runner-a", TaskResultFrame{work.assignment_id, TaskOutcome::Done, "済み", std::nullopt, std::nullopt});
	const auto again = t.take();
	LAPILLI_CHECK(ack_of(again)->accepted && ack_of(again)->reason == std::optional<std::string>("duplicate"));
}

LAPILLI_TEST("再起動の後も持ち主が戻らなければ、渡し直さず人へ返す") {
	Kept t;
	const auto work = t.lease();
	t.restart();
	t.clock += kTaskLeaseMs;
	t.ledger->tick();
	const auto view = *t.ledger->get(work.task_id);
	LAPILLI_CHECK(view.state == AssignmentState::NeedsHuman && view.result_unknown);
	t.restart();
	LAPILLI_CHECK(t.ledger->get(work.task_id)->result_unknown);
}

LAPILLI_TEST("精査を通った段と、断ったランナーは、再起動の後も覚えている") {
	Kept t;
	const auto review = t.lease(TaskStage::Review);
	t.ledger->handle_frame("runner-a", TaskVerdictFrame{review.assignment_id, TaskVerdict::Proceed, "未着手"});
	t.ledger->handle_frame("runner-a", claim());
	const auto work = assignments(t.take()).at(0).assignment;
	t.ledger->handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Declined, "空きが無い"));
	t.restart();
	t.take();
	t.ledger->handle_frame("runner-a", claim());
	LAPILLI_CHECK(assignments(t.take()).empty());
	t.ledger->handle_frame("runner-b", claim());
	LAPILLI_CHECK(assignments(t.take()).at(0).assignment.stage == TaskStage::Work);
	LAPILLI_CHECK_EQ(t.ledger->get(review.task_id)->verdict->reason, std::string("未着手"));
}

LAPILLI_TEST("残せない間は、積まず、配らず、結果を受け取ったと答えない") {
	Kept t;
	t.ledger->handle_frame("runner-a", claim());
	t.take();
	t.writable = false;
	LAPILLI_CHECK_THROWS(t.ledger->submit(task()));
	LAPILLI_CHECK(t.ledger->list().empty());
	t.writable = true;
	t.ledger->detach("runner-a");
	const auto id = t.ledger->submit(task(TaskStage::Work)).task_id;
	t.writable = false;
	t.ledger->handle_frame("runner-a", claim());
	LAPILLI_CHECK(assignments(t.take()).empty());
	LAPILLI_CHECK(t.ledger->get(id)->state == AssignmentState::Queued);
	t.writable = true;
	t.ledger->tick();
	const auto work = assignments(t.take()).at(0).assignment;
	t.writable = false;
	t.ledger->handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "済み"));
	LAPILLI_CHECK(!ack_of(t.take()));
	LAPILLI_CHECK(t.ledger->get(id)->state == AssignmentState::Leased);
	t.writable = true;
	t.ledger->handle_frame("runner-a", result(work.assignment_id, TaskOutcome::Done, "済み"));
	LAPILLI_CHECK(ack_of(t.take())->accepted);
}

LAPILLI_TEST("同じ鍵では二度積まず、変わるたびに知らせ、終わった行は 30 日で消える") {
	Kept t;
	auto input = task(TaskStage::Work);
	input.origin = "test:1";
	const auto id = t.ledger->submit(input).task_id;
	LAPILLI_CHECK_EQ(t.ledger->submit(input).task_id, id);
	LAPILLI_CHECK_EQ(t.ledger->list().size(), std::size_t{1});
	LAPILLI_CHECK(t.changed == std::vector<std::string>{id});
	t.ledger->handle_frame("runner-a", claim());
	t.ledger->handle_frame("runner-a", result(assignments(t.take()).at(0).assignment.assignment_id, TaskOutcome::Done, "済み"));
	LAPILLI_CHECK_EQ(t.changed.size(), std::size_t{3});
	//依頼文は、もう配らないので消えている
	LAPILLI_CHECK(t.store.load({}).at(0).brief.empty());
	t.clock += kTaskRetentionMs;
	t.ledger->tick();
	LAPILLI_CHECK(t.ledger->get(id).has_value());
	t.clock += 1;
	t.ledger->tick();
	LAPILLI_CHECK(!t.ledger->get(id) && !t.ledger->find("test:1"));
	LAPILLI_CHECK(t.store.load({}).empty());
	//外した行も消える
	const auto taken = t.ledger->submit(input).task_id;
	LAPILLI_CHECK(t.ledger->withdraw(taken) && t.store.load({}).empty() && !t.ledger->find("test:1"));
}

LAPILLI_TEST("読めない行は飛ばして知らせ、ほかの行は戻す") {
	const auto dir = std::filesystem::temp_directory_path() / ("cc-ledger-" + concordia::shared::random_uuid());
	std::filesystem::create_directories(dir);
	{
		const auto open = [&] { return lapilli::sqlite::Database::open((dir / "cc.db").string(), {.create = true}); };
		TaskStore store(open());
		LedgerTask row;
		row.record = new_assignment_record("task-1");
		store.save({&row});
		auto raw = open();
		raw.exec("INSERT INTO federation_tasks (task_id, state, created_at, updated_at, task_json) VALUES ('task-2', 'later', 0, 0, '{}')");
		std::vector<std::string> log;
		LAPILLI_CHECK_EQ(store.load([&](const std::string& line) { log.push_back(line); }).size(), std::size_t{1});
		LAPILLI_CHECK(log.size() == 1 && log[0].find("task-2") != std::string::npos);
	}
	std::filesystem::remove_all(dir);
}
