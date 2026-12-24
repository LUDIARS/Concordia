// Domain: ana-engine
// agent.task.run の受付・結果・再起動 (本物の台帳と、一時の SQLite ファイル)
#include "ana/connect/agent_runs.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <filesystem>
#include <thread>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::federation;
using ApiError = concordia::ana::ErrorCode;

namespace {

constexpr const char* kBrief = "README を直す";

struct TempFile {
	std::filesystem::path path = std::filesystem::temp_directory_path() / ("ana-agent-runs-" + lapilli::crypto::random_hex(8) + ".db");
	~TempFile() {
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
	}
};

struct Setup {
	TempFile file;
	std::int64_t clock = 1'766'500'000'000;
	int counter = 0;
	std::vector<Frame> sent;
	nexus::ObservationStore observations;
	std::unique_ptr<TaskLedger> ledger;
	std::unique_ptr<AgentRuns> runs;

	Setup() { restart(); }

	//Cc の再起動: 台帳は消え、SQLite は残る。台帳の番号は最初から振り直す (前の世代と重なる)
	void restart() {
		runs.reset();
		counter = 0;
		TaskLedgerDeps deps;
		deps.send = [this](const std::string&, const Frame& frame) {
			sent.push_back(frame);
			return true;
		};
		deps.now = [this] { return clock; };
		deps.new_id = [this](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++counter); };
		ledger = std::make_unique<TaskLedger>(std::move(deps));
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		AgentRunsDeps run_deps;
		run_deps.ledger = ledger.get();
		run_deps.observations = &observations;
		run_deps.brief = [](const std::string&, const std::string&, const std::string& id) {
			return id == "brief-1" ? std::optional<std::string>(kBrief) : std::nullopt;
		};
		run_deps.now = [this] { return clock; };
		runs = std::make_unique<AgentRuns>(lapilli::sqlite::Database::open(file.path.string(), options), std::move(run_deps));
	}
	void claim(const std::string& runner, int capacity = 1) {
		TaskClaimFrame frame;
		frame.request_id = "c-1";
		frame.capacity = capacity;
		frame.capabilities = {RunnerKind::Personal, {"claude"}, {"concordia"}, {TaskContract::Subscription}, TaskDataClass::Internal};
		ledger->handle_frame(runner, frame);
	}
	//最後に配られた貸出
	TaskAssignment assigned() const {
		for (auto it = sent.rbegin(); it != sent.rend(); ++it) {
			const auto* frame = std::get_if<TaskAssignFrame>(&*it);
			if (frame != nullptr && !frame->assignments.empty()) return frame->assignments.back();
		}
		throw std::runtime_error("nothing assigned");
	}
	void verdict(const std::string& runner, TaskVerdict value) { ledger->handle_frame(runner, TaskVerdictFrame{assigned().assignment_id, value, "理由"}); }
	void deliver(const std::string& runner, TaskOutcome outcome) {
		ledger->handle_frame(runner, TaskResultFrame{assigned().assignment_id, outcome, "要約", "https://example.com/pr/1", std::nullopt});
	}
	//精査を通し、作業の段の貸出を持たせる
	void start_work(const std::string& runner = "pc-1") {
		claim(runner);
		verdict(runner, TaskVerdict::Proceed);
		claim(runner);
	}
	void expire_lease() {
		clock += kTaskLeaseMs;
		ledger->tick();
	}
};

Pin pin() {
	const auto catalog = parse_catalog(agent_runs_catalog()).value();
	return {catalog.service, std::string(kAgentTaskRun), catalog.action(kAgentTaskRun)->version, catalog.revision, catalog.decl_rev, 1};
}

ExecuteRequest request(const Setup& s, const std::string& kick = "kick-1") {
	ExecuteRequest out;
	out.ctx = {"t", "concordia", "chain", "call", std::nullopt};
	out.target = {pin(), kick, 1};
	out.idem = "idem-1";
	out.input_hash = std::string(64, 'a');
	out.args = Json{{"brief", "brief-1"}, {"brief-hash", lapilli::crypto::sha256_hex(kBrief)}, {"data-class", "internal"},
		{"provider", "claude"}, {"untrusted-input", false}};
	out.accept_by = s.clock + 1000;
	out.deadline = s.clock + 2000;
	return out;
}
GetStatusRequest status_of(const ExecuteRequest& r) { return {r.ctx, r.target, std::nullopt, std::nullopt}; }
CancelRequest cancel_of(const ExecuteRequest& r, const Snapshot& snapshot, const Setup& s) {
	return {r.ctx, r.target, snapshot.execution, "cancel-1", snapshot.seq, s.clock + 1000, "stop", std::nullopt};
}

template <class T>
bool refused_as(const CallResult<T>& reply, ApiError code) { return !reply && reply.error().kind == CallFailure::Kind::refused && reply.error().code == code; }
template <class T>
bool is_unknown(const CallResult<T>& reply) { return !reply && reply.error().kind == CallFailure::Kind::unreachable; }

Snapshot status(Setup& s, const ExecuteRequest& r) {
	const auto reply = s.runs->get_status(status_of(r), {});
	LAPILLI_CHECK(reply.has_value());
	return reply->data;
}
//終わった結果が宣言どおりかも確かめる
Result result(Setup& s, const ExecuteRequest& r) {
	const auto reply = s.runs->get_result({r.ctx, r.target, std::nullopt, std::nullopt}, {});
	LAPILLI_CHECK(reply.has_value());
	LAPILLI_CHECK(parse_get_result_reply(to_json(reply->data)).has_value());
	const auto catalog = parse_catalog(agent_runs_catalog()).value();
	LAPILLI_CHECK(!check_result(*reply->data.result, reply->data.snapshot, r.target, *catalog.action(kAgentTaskRun)));
	return *reply->data.result;
}

} // namespace

LAPILLI_TEST("the declaration is valid and does not promise a cancel") {
	const auto catalog = parse_catalog(agent_runs_catalog());
	LAPILLI_CHECK(catalog.has_value());
	const auto& exec = catalog->action(kAgentTaskRun)->exec;
	LAPILLI_CHECK(exec.job && exec.write && !exec.cooperative_cancel);
	Setup s;
	const auto reply = s.runs->describe({request(s).ctx, "nexus", std::nullopt}, {});
	LAPILLI_CHECK(reply.has_value() && reply->data.decl_rev == catalog->decl_rev);
	LAPILLI_CHECK(refused_as(s.runs->describe({request(s).ctx, "nexus", std::string(64, 'b')}, {}), ApiError::version_unsupported));
	LAPILLI_CHECK(refused_as(s.runs->describe({request(s).ctx, "lictor", std::nullopt}, {}), ApiError::not_found));
}

LAPILLI_TEST("a run goes from acceptance to a result, moving seq on every change") {
	Setup s;
	const auto r = request(s);
	const auto accepted = s.runs->execute(r, {});
	LAPILLI_CHECK(accepted.has_value());
	LAPILLI_CHECK(accepted->data.snapshot.status == ExecStatus::accepted);
	LAPILLI_CHECK_EQ(accepted->data.snapshot.seq, std::int64_t{1});
	LAPILLI_CHECK(refused_as(s.runs->get_result({r.ctx, r.target, std::nullopt, std::nullopt}, {}), ApiError::not_ready));

	s.claim("pc-1");
	LAPILLI_CHECK_EQ(s.assigned().brief, std::string(kBrief));
	LAPILLI_CHECK(s.assigned().stage == TaskStage::Review);
	const auto reviewing = status(s, r);
	LAPILLI_CHECK(reviewing.status == ExecStatus::running && reviewing.seq == 2);
	LAPILLI_CHECK_EQ(status(s, r).seq, std::int64_t{2});
	s.verdict("pc-1", TaskVerdict::Proceed);
	s.claim("pc-1");
	const auto working = status(s, r);
	LAPILLI_CHECK(working.status == ExecStatus::running && working.seq == 3);

	s.deliver("pc-1", TaskOutcome::Done);
	LAPILLI_CHECK_EQ(s.runs->sync(), std::size_t{1});
	const auto done = result(s, r);
	LAPILLI_CHECK(done.status == ExecStatus::succeeded && done.effect == Effect::committed);
	LAPILLI_CHECK_EQ(*done.outcome, std::string("done"));
	const auto view = s.runs->view(accepted->data.snapshot.execution);
	LAPILLI_CHECK_EQ(*view->summary, std::string("要約"));
	LAPILLI_CHECK_EQ(*view->result_url, std::string("https://example.com/pr/1"));
	LAPILLI_CHECK_EQ(view->snapshot.seq, std::int64_t{4});
}

LAPILLI_TEST("the review verdicts and an agent failure are different endings") {
	for (const auto& [verdict, name] : std::vector<std::pair<TaskVerdict, std::string>>{
			 {TaskVerdict::AlreadyDone, "already-done"}, {TaskVerdict::NeedsHuman, "needs-person"}, {TaskVerdict::Reject, "rejected"}}) {
		Setup s;
		const auto r = request(s);
		LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
		s.claim("pc-1");
		s.verdict("pc-1", verdict);
		const auto ended = result(s, r);
		LAPILLI_CHECK(ended.outcome == name && ended.effect == Effect::none);
	}
	Setup s;
	const auto r = request(s);
	LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
	s.start_work();
	s.deliver("pc-1", TaskOutcome::Failed);
	const auto failed = result(s, r);
	LAPILLI_CHECK(failed.status == ExecStatus::failed && failed.effect == Effect::unknown);
	LAPILLI_CHECK(failed.error->kind == "agent-failed" && !failed.error->retryable);
}

LAPILLI_TEST("the same request is accepted once") {
	Setup s;
	const auto r = request(s);
	const auto first = s.runs->execute(r, {});
	s.clock += 5000;	//受付の期限の後でも、受け付け済みなら記録を返す
	const auto again = s.runs->execute(r, {});
	LAPILLI_CHECK(again.has_value() && again->data.snapshot == first->data.snapshot);
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{1});

	//受付が不明なまま新しい kick で出し直されたら、前の記録を返す
	auto reissued = request(s, "kick-2");
	reissued.previous_kick = "kick-1";
	LAPILLI_CHECK_EQ(s.runs->execute(reissued, {})->data.snapshot.execution, first->data.snapshot.execution);
	LAPILLI_CHECK(refused_as(s.runs->execute(request(s, "kick-3"), {}), ApiError::idem_conflict));
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{1});
}

LAPILLI_TEST("concurrent copies of one request create one task") {
	Setup s;
	const auto r = request(s);
	std::atomic<int> accepted = 0;
	{
		std::vector<std::jthread> threads;
		for (int i = 0; i < 8; ++i) threads.emplace_back([&] { accepted += s.runs->execute(r, {}).has_value() ? 1 : 0; });
	}
	LAPILLI_CHECK_EQ(accepted.load(), 8);
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{1});
}

LAPILLI_TEST("one idem never covers two contents") {
	Setup s;
	const auto r = request(s);
	LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
	auto other = request(s, "kick-2");
	other.input_hash = std::string(64, 'b');
	LAPILLI_CHECK(refused_as(s.runs->execute(other, {}), ApiError::idem_conflict));
	auto reused = request(s);
	reused.idem = "idem-2";
	LAPILLI_CHECK(refused_as(s.runs->execute(reused, {}), ApiError::idem_conflict));
	//別の project の同じ名前は別の依頼
	auto elsewhere = request(s);
	elsewhere.ctx.project = "other";
	LAPILLI_CHECK(s.runs->execute(elsewhere, {}).has_value());
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{2});
}

LAPILLI_TEST("a request that cannot be accepted leaves nothing behind") {
	Setup s;
	const auto check = [&s](const std::function<void(ExecuteRequest&)>& change, ApiError code) {
		auto r = request(s);
		change(r);
		LAPILLI_CHECK(refused_as(s.runs->execute(r, {}), code));
		LAPILLI_CHECK(refused_as(s.runs->get_status(status_of(r), {}), ApiError::not_found));
	};
	check([&s](auto& r) { r.accept_by = s.clock - 1; }, ApiError::expired);
	check([](auto& r) { r.target.pin.decl_rev = std::string(64, 'c'); }, ApiError::pin_mismatch);
	check([](auto& r) { r.target.pin.contract_version = 2; }, ApiError::version_unsupported);
	check([](auto& r) { r.args["note"] = "x"; }, ApiError::invalid_argument);
	check([](auto& r) { r.args.erase("provider"); }, ApiError::invalid_argument);
	check([](auto& r) { r.args["brief"] = "brief-2"; }, ApiError::precondition_failed);
	check([](auto& r) { r.args["brief-hash"] = std::string(64, 'd'); }, ApiError::precondition_failed);
	check([](auto& r) { r.target.attempt = 2, r.previous_kick = "kick-0"; }, ApiError::precondition_failed);
	LAPILLI_CHECK(s.ledger->list().empty());
}

LAPILLI_TEST("after a restart an unfinished run is unknown and a finished one is kept") {
	Setup s;
	//最初のタスク (task-1)。合うランナーがいないので待ち行列に残る
	auto open = request(s, "kick-2");
	open.idem = "idem-2";
	open.args["provider"] = "codex";
	const auto open_execution = s.runs->execute(open, {})->data.snapshot.execution;
	const auto finished = request(s);
	const auto finished_execution = s.runs->execute(finished, {})->data.snapshot.execution;
	s.start_work();
	s.deliver("pc-1", TaskOutcome::Done);
	const auto kept = result(s, finished);

	s.restart();
	//新しい台帳に同じ番号のタスクができても取り違えない
	auto fresh = request(s, "kick-3");
	fresh.idem = "idem-3";
	const auto fresh_execution = s.runs->execute(fresh, {})->data.snapshot.execution;
	LAPILLI_CHECK(s.runs->view(fresh_execution)->task_id == s.runs->view(open_execution)->task_id);
	LAPILLI_CHECK_EQ(result(s, finished).id, kept.id);
	LAPILLI_CHECK(s.runs->execute(finished, {})->data.snapshot.status == ExecStatus::succeeded);
	LAPILLI_CHECK(is_unknown(s.runs->get_status(status_of(open), {})));
	LAPILLI_CHECK(is_unknown(s.runs->get_result({open.ctx, open.target, std::nullopt, std::nullopt}, {})));
	LAPILLI_CHECK(is_unknown(s.runs->execute(open, {})));
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{1});
	const auto view = s.runs->view(open_execution);
	LAPILLI_CHECK(view->unknown_reason.has_value() && !is_terminal(view->snapshot.status));
	LAPILLI_CHECK(s.runs->durable_ledger());
	LAPILLI_CHECK(!s.runs->view(finished_execution)->unknown_reason);
}

LAPILLI_TEST("a cancel never rewrites the run it could not stop") {
	Setup s;
	const auto r = request(s);
	LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
	s.start_work();
	const auto running = status(s, r);
	LAPILLI_CHECK(refused_as(s.runs->cancel(cancel_of(r, running, s), {}), ApiError::cancel_unsupported));
	LAPILLI_CHECK(status(s, r) == running);
	auto late = cancel_of(r, running, s);
	late.valid_until = s.clock - 1;
	LAPILLI_CHECK(refused_as(s.runs->cancel(late, {}), ApiError::stale_cancel));

	//取消を出している間に成功が届いた
	s.deliver("pc-1", TaskOutcome::Done);
	const auto cancel = s.runs->cancel(cancel_of(r, running, s), {});
	LAPILLI_CHECK(cancel.has_value() && cancel->data.disposition == CancelDisposition::already_terminal);
	LAPILLI_CHECK(result(s, r).status == ExecStatus::succeeded);
}

LAPILLI_TEST("racing cancels and a success always end in the success") {
	for (int round = 0; round < 20; ++round) {
		Setup s;
		const auto r = request(s);
		LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
		s.start_work();
		const auto running = status(s, r);
		std::atomic<bool> unexpected = false;
		{
			std::jthread success([&] { s.deliver("pc-1", TaskOutcome::Done); });
			std::jthread cancel([&] {
				const auto reply = s.runs->cancel(cancel_of(r, running, s), {});
				unexpected = !reply && !refused_as(reply, ApiError::cancel_unsupported);
			});
		}
		LAPILLI_CHECK(!unexpected);
		LAPILLI_CHECK(result(s, r).status == ExecStatus::succeeded);
	}
}

LAPILLI_TEST("an expired lease is not an ending") {
	Setup s;
	const auto r = request(s);
	LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
	s.start_work();
	s.expire_lease();
	const auto requeued = status(s, r);
	LAPILLI_CHECK(requeued.status == ExecStatus::running);
	//上限まで貸し直した行は台帳では failed だが、誰も結果を届けていない
	while (s.ledger->list().front().state != AssignmentState::Failed) {
		s.claim("pc-1");
		s.expire_lease();
	}
	LAPILLI_CHECK(is_unknown(s.runs->get_status(status_of(r), {})));
	LAPILLI_CHECK(is_unknown(s.runs->get_status(status_of(r), {})));
}

LAPILLI_TEST("a request every runner declined can be tried again") {
	Setup s;
	const auto r = request(s);
	LAPILLI_CHECK(s.runs->execute(r, {}).has_value());
	for (const auto* runner : {"pc-1", "pc-2", "pc-3"}) {
		s.claim(runner);
		s.deliver(runner, TaskOutcome::Declined);
	}
	const auto declined = result(s, r);
	LAPILLI_CHECK(declined.status == ExecStatus::failed && declined.effect == Effect::none);
	LAPILLI_CHECK(declined.error->kind == "no-runner-accepted" && declined.error->retryable);
	auto retry = request(s, "kick-2");
	retry.target.attempt = 2;
	retry.previous_kick = "kick-1";
	LAPILLI_CHECK(s.runs->execute(retry, {})->data.snapshot.status == ExecStatus::accepted);
	LAPILLI_CHECK_EQ(s.ledger->list().size(), std::size_t{2});
}

LAPILLI_TEST("an ended session is shown and does not end the run") {
	Setup s;
	const auto r = request(s);
	const auto execution = s.runs->execute(r, {})->data.snapshot.execution;
	s.start_work();
	const auto running = status(s, r);
	const auto task_id = *s.runs->view(execution)->task_id;
	nexus::Observation seen;
	seen.provider = "claude";
	seen.native_session_id = "run-1";
	seen.revision = 1;
	seen.state = "ended";
	seen.task_keys = {task_id};
	nexus::Observation unrelated = seen;
	unrelated.native_session_id = "run-2";
	unrelated.task_keys = {"task-other"};
	s.observations.apply("pc-1", {"snap", true, "", {seen, unrelated}}, s.clock);

	const auto sessions = s.runs->agent_sessions_for(execution);
	LAPILLI_CHECK_EQ(sessions.size(), std::size_t{1});
	LAPILLI_CHECK(sessions[0].session_id == "run-1" && sessions[0].state == "ended" && !sessions[0].stale);
	LAPILLI_CHECK(status(s, r) == running);
	s.clock += nexus::kStaleAfterMs + 1;
	LAPILLI_CHECK(s.runs->agent_sessions_for(execution)[0].stale);
	LAPILLI_CHECK(s.runs->agent_sessions_for("exec-none").empty());
}
