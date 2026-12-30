// Domain: gen5-flow
// 実装のジョブを配分に出す (計画の決定 21)。台帳は偽物の口に差し替え、台帳の状態の読み替えは本物の行で確かめる
#include "federation/ledger_distributor.hpp"
#include "gen5/implement_job.hpp"
#include "gen5/keys.hpp"
#include "gen5/steps.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <map>

using namespace concordia::gen5;
namespace fed = concordia::federation;

namespace {

struct FakeLedger final : StageLedger {
	std::map<std::string, ObservedEvent> events;
	std::optional<std::string> latest_summary(const std::string&, const std::string&) const override { return std::nullopt; }
	bool has_event(const std::string& key) const override { return events.contains(key); }
	std::optional<ObservedEvent> find_event(const std::string& key) const override {
		const auto it = events.find(key);
		if (it == events.end()) return std::nullopt;
		return it->second;
	}
};

struct FakeWriter final : EventWriter {
	std::vector<EventInput> recorded;
	bool record(const EventInput& input) override {
		for (const auto& r : recorded)
			if (r.event_key == input.event_key) return false;
		recorded.push_back(input);
		return true;
	}
	std::vector<std::string> kinds() const {
		std::vector<std::string> out;
		for (const auto& r : recorded) out.push_back(r.kind);
		return out;
	}
};

struct FakeTasks final : TaskDistributor {
	std::vector<DistributedTaskRequest> submitted;
	std::map<std::string, DistributedTaskStatus> states;
	std::string submit(const DistributedTaskRequest& request) override {
		submitted.push_back(request);
		const std::string id = "task-" + std::to_string(submitted.size());
		states[id] = {};
		return id;
	}
	std::optional<DistributedTaskStatus> status(const std::string& id) const override {
		const auto it = states.find(id);
		if (it == states.end()) return std::nullopt;
		return it->second;
	}
};

struct Setup {
	FakeLedger ledger;
	FakeWriter writer;
	FakeTasks tasks;
	std::int64_t clock = 1'000'000;
	ImplementJob job{ImplementJobDeps{&ledger, &writer, &tasks, [this] { return clock; }}};
	EnabledProject project{"ICE", "ICE", std::nullopt, {}};
	ObservedEvent origin{"cc:gen5-actio-task:abc", "cc", kActioTaskKind, "ICE", std::string("conflux:variant-7"), "system",
		"Actio にタスクを作りました (T-42): 採用: 敵の出現を遅らせる", std::nullopt};
	Job current;

	Setup() {
		ledger.events[origin.event_key] = origin;
		current.key = gen5_job_key(JobKind::Implement, origin.event_key);
		current.kind = JobKind::Implement;
		current.project_code = "ICE";
		current.origin_key = origin.event_key;
	}
	JobOutcome run() {
		const auto outcome = job.run(current, project);
		if (outcome.payload.set) current.payload = outcome.payload.value;
		return outcome;
	}
};

} // namespace

LAPILLI_TEST("Actio のタスク ID と作業ブランチは元の記録から決まる (TS 版と同じ書式)") {
	LAPILLI_CHECK(read_actio_task_id("Actio にタスクを作りました (T-42): 採用: x") == std::optional<std::string>("T-42"));
	LAPILLI_CHECK(!read_actio_task_id("Actio にタスクを作りました (): x").has_value());
	LAPILLI_CHECK(!read_actio_task_id("Actio にタスクを作りました (a b): x").has_value());
	LAPILLI_CHECK(!read_actio_task_id("別の記録 (T-1)").has_value());
	LAPILLI_CHECK_EQ(implement_branch("cc:x"), "gen5/implement-" + gen5_digest("cc:x").substr(0, 12));
}

LAPILLI_TEST("実装のジョブ: 初回は台帳に積んで implement-started を残し、待つ (回数は数えない)") {
	Setup s;
	const auto outcome = s.run();
	LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Retry);
	LAPILLI_CHECK(!outcome.count_attempt);
	LAPILLI_CHECK_EQ(outcome.delay_ms, kImplementPollMs);
	LAPILLI_CHECK_EQ(s.tasks.submitted.size(), std::size_t{1});
	const auto& request = s.tasks.submitted[0];
	LAPILLI_CHECK_EQ(request.project, std::string("ICE"));
	LAPILLI_CHECK_EQ(request.provider, std::string("claude"));
	const std::string branch = implement_branch(s.origin.event_key);
	LAPILLI_CHECK(request.brief.find(branch) != std::string::npos);
	LAPILLI_CHECK(request.brief.find("T-42") != std::string::npos);
	LAPILLI_CHECK(request.brief.find("conflux:variant-7") != std::string::npos);
	LAPILLI_CHECK_EQ(s.writer.recorded.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(s.writer.recorded[0].kind, std::string(kImplementStartedKind));
	LAPILLI_CHECK_EQ(s.writer.recorded[0].event_key, gen5_event_key(kImplementStartedKind, s.origin.event_key));
	const auto payload = lapilli::json::try_parse(*s.current.payload);
	LAPILLI_CHECK_EQ((*payload)["distributedTaskId"].get<std::string>(), std::string("task-1"));
	LAPILLI_CHECK_EQ((*payload)["taskId"].get<std::string>(), std::string("T-42"));
}

LAPILLI_TEST("実装のジョブ: 作業中は積み直さずに待ち、済めば implement-finished を残して終える") {
	Setup s;
	s.run();
	s.clock += 60'000;
	LAPILLI_CHECK(s.run().kind == JobOutcome::Kind::Retry);
	LAPILLI_CHECK_EQ(s.tasks.submitted.size(), std::size_t{1});
	s.tasks.states["task-1"] = {DistributedTaskStatus::State::Done, "ブランチにコミットしました"};
	const auto outcome = s.run();
	LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Done);
	const std::vector<std::string> expected = {kImplementStartedKind, kImplementFinishedKind};
	LAPILLI_CHECK(s.writer.kinds() == expected);
	LAPILLI_CHECK(s.writer.recorded[1].summary.find("ブランチにコミットしました") != std::string::npos);
}

LAPILLI_TEST("実装のジョブ: 精査で止まれば refused、作業の失敗は failed を残して失敗で終える") {
	{
		Setup s;
		s.run();
		s.tasks.states["task-1"] = {DistributedTaskStatus::State::Refused, "人の判断が要る"};
		const auto outcome = s.run();
		LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Failed);
		LAPILLI_CHECK_EQ(outcome.reason, std::string("人の判断が要る"));
		LAPILLI_CHECK_EQ(s.writer.recorded.back().kind, std::string(kImplementRefusedKind));
	}
	{
		Setup s;
		s.run();
		s.tasks.states["task-1"] = {DistributedTaskStatus::State::Failed, ""};
		const auto outcome = s.run();
		LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Failed);
		LAPILLI_CHECK_EQ(outcome.reason, std::string("failed"));
		LAPILLI_CHECK_EQ(s.writer.recorded.back().kind, std::string(kImplementFailedKind));
	}
}

LAPILLI_TEST("実装のジョブ: 台帳が答えを持たない (管制の再起動) なら積み直し、別のキーで記録する") {
	Setup s;
	s.run();
	s.tasks.states.clear();
	const auto outcome = s.run();
	LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Retry);
	LAPILLI_CHECK_EQ(s.tasks.submitted.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(s.writer.recorded.size(), std::size_t{2});
	LAPILLI_CHECK(s.writer.recorded[1].event_key != s.writer.recorded[0].event_key);
	LAPILLI_CHECK(s.writer.recorded[1].summary.find("積み直しました") != std::string::npos);
	const auto payload = lapilli::json::try_parse(*s.current.payload);
	LAPILLI_CHECK_EQ((*payload)["distributedTaskId"].get<std::string>(), std::string("task-2"));
}

LAPILLI_TEST("実装のジョブ: 24 時間配られないままなら failed を残して終える") {
	Setup s;
	s.run();
	s.clock += kImplementWaitMaxMs;
	const auto outcome = s.run();
	LAPILLI_CHECK(outcome.kind == JobOutcome::Kind::Failed);
	LAPILLI_CHECK_EQ(s.writer.recorded.back().kind, std::string(kImplementFailedKind));
}

LAPILLI_TEST("実装のジョブ: 元の記録が無ければ積まずに失敗で終える") {
	Setup s;
	s.ledger.events.clear();
	LAPILLI_CHECK(s.run().kind == JobOutcome::Kind::Failed);
	LAPILLI_CHECK(s.tasks.submitted.empty());
	LAPILLI_CHECK(s.writer.recorded.empty());
}

LAPILLI_TEST("台帳の状態の読み替え: 待ち・済み (済んでいた含む)・失敗・断られた") {
	using State = DistributedTaskStatus::State;
	fed::TaskView view;
	view.state = fed::AssignmentState::Queued;
	LAPILLI_CHECK(fed::distributed_status_of(view).state == State::Pending);
	view.state = fed::AssignmentState::Leased;
	LAPILLI_CHECK(fed::distributed_status_of(view).state == State::Pending);
	view.state = fed::AssignmentState::Done;
	view.verdict = fed::TaskVerdictView{"already-done", "もう入っている"};
	auto status = fed::distributed_status_of(view);
	LAPILLI_CHECK(status.state == State::Done);
	LAPILLI_CHECK_EQ(status.summary, std::string("もう入っている"));
	view.result = fed::TaskResultView{"done", "済んだ", std::nullopt, std::nullopt};
	LAPILLI_CHECK_EQ(fed::distributed_status_of(view).summary, std::string("済んだ"));
	view.state = fed::AssignmentState::Failed;
	LAPILLI_CHECK(fed::distributed_status_of(view).state == State::Failed);
	view.result.reset();
	view.state = fed::AssignmentState::NeedsHuman;
	view.verdict = fed::TaskVerdictView{"needs-human", "範囲が曖昧"};
	status = fed::distributed_status_of(view);
	LAPILLI_CHECK(status.state == State::Refused);
	LAPILLI_CHECK_EQ(status.summary, std::string("範囲が曖昧"));
	view.state = fed::AssignmentState::Rejected;
	LAPILLI_CHECK(fed::distributed_status_of(view).state == State::Refused);
}

LAPILLI_TEST("台帳への口: 積んだタスクは組織キー・社内・未信頼でない印で台帳に入り、知らない ID は nullopt") {
	int ids = 0;
	fed::TaskLedger ledger(fed::TaskLedgerDeps{
		[](const std::string&, const fed::Frame&) { return false; }, {}, [] { return std::int64_t{1000}; },
		[&ids](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++ids); }});
	fed::LedgerTaskDistributor distributor(ledger);
	const auto id = distributor.submit({"ICE", "claude", "brief"});
	const auto row = ledger.get(id);
	LAPILLI_CHECK(row.has_value());
	LAPILLI_CHECK(row->data_class == fed::TaskDataClass::Internal);
	LAPILLI_CHECK(!row->untrusted_input);
	LAPILLI_CHECK(row->stage == fed::TaskStage::Review);
	LAPILLI_CHECK(distributor.status(id)->state == DistributedTaskStatus::State::Pending);
	LAPILLI_CHECK(!distributor.status("task-unknown").has_value());
}
