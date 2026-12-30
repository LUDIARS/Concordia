// Domain: ana-engine
#include "ana/connect/agent_runs.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <concepts>
#include <stdexcept>

namespace concordia::ana {

using federation::AssignmentState;
using federation::TaskOutcome;
using federation::TaskStage;
using federation::TaskVerdict;
using federation::TaskView;

namespace {

constexpr std::size_t kMaxBriefLetters = 8000;	//連合のフレームの brief の上限 (JS の長さ)

constexpr const char* kCatalog = R"JSON({
  "schema": "1.0.0",
  "service": "nexus",
  "revision": 1,
  "summary": "エージェントの走行を管制のタスク台帳を通して頼む",
  "answers": [{
    "subject": "agent.task.run",
    "version": "1.0.0",
    "summary": "精査を通してからエージェントに作業を頼む",
    "needs": {
      "brief": {"type": "id", "required": true},
      "brief-hash": {"type": "hash", "required": true},
      "data-class": {"type": "enum", "values": ["confidential", "customer-data", "internal", "personal-data", "public"], "required": true},
      "provider": {"type": "id", "required": true},
      "untrusted-input": {"type": "bool", "required": true}
    },
    "outcomes": [
      {"name": "already-done", "gives": {"task": {"type": "id", "required": true}}, "touches": []},
      {"name": "done", "gives": {"task": {"type": "id", "required": true}}, "touches": []},
      {"name": "needs-person", "gives": {"task": {"type": "id", "required": true}}, "touches": []},
      {"name": "rejected", "gives": {"task": {"type": "id", "required": true}}, "touches": []}
    ],
    "errors": [
      {"name": "agent-failed", "retryable": false, "effect": "unknown", "recovery": "reconcile"},
      {"name": "no-runner-accepted", "retryable": true, "effect": "none", "recovery": "retry"}
    ],
    "events": [],
    "exec": {
      "mode": "job", "effect": "write", "dedupe": "durable", "cancel": "none", "waitMs": 1000, "timeoutMs": 86400000,
      "heartbeatMs": 300000, "retainMs": 7776000000, "maxAttempts": 3, "via": "relay", "report": "self"
    },
    "auth": {"actor": "service", "scopes": ["agent.task.run"], "resource": ["project", "brief"], "approval": "none"},
    "lifecycle": {"state": "active"}
  }],
  "asks": [],
  "tells": [],
  "hears": [],
  "machines": []
})JSON";

CallFailure refused(ErrorCode code, std::string message, bool retryable = false) {
	return {CallFailure::Kind::refused, code, retryable, std::move(message), {}};
}
CallFailure unknown(std::string message) { return {CallFailure::Kind::unreachable, ErrorCode::unavailable, false, std::move(message), {}}; }

template <class T>
Replied<T> replied(T data) {
	Replied<T> out;
	out.data = std::move(data);
	return out;
}

//SQLite の失敗で保存できたか分からないときは、断ったとは言わない
template <std::invocable F>
auto guarded(F&& work) -> decltype(work()) {
	try {
		return work();
	} catch (const std::exception&) {
		return std::unexpected(unknown("受付の記録を読み書きできない"));
	}
}

std::string mark_of(const TaskView& view) { return std::string(name_of(view.state)) + "/" + std::string(name_of(view.stage)); }

//台帳の行から分かる業務の結論
struct Conclusion {
	ExecStatus status = ExecStatus::succeeded;
	Effect effect = Effect::none;
	std::string name;	//結論か失敗の名前 (宣言のもの)
};
struct LedgerReading {
	std::optional<Conclusion> conclusion;
	std::optional<std::string> unknown;
};

LedgerReading read_ledger(const TaskView& view) {
	const auto concluded = [](ExecStatus status, Effect effect, const char* name) { return LedgerReading{Conclusion{status, effect, name}, std::nullopt}; };
	const auto delivered = [&view](TaskOutcome outcome) { return view.result && view.result->outcome == name_of(outcome); };
	//精査の結論は作業の前に出る。作業の段に入った後なら、何が残ったかは分からない
	const auto verdict_effect = view.stage == TaskStage::Work ? Effect::unknown : Effect::none;
	switch (view.state) {
	case AssignmentState::Queued:
	case AssignmentState::Leased: return {};
	case AssignmentState::Done:
		if (delivered(TaskOutcome::Done)) return concluded(ExecStatus::succeeded, Effect::committed, "done");
		return concluded(ExecStatus::succeeded, verdict_effect, "already-done");
	case AssignmentState::NeedsHuman:
		if (view.result_unknown) return {std::nullopt, "貸出が期限切れになり、結果が届いていない"};
		return concluded(ExecStatus::succeeded, verdict_effect, "needs-person");
	case AssignmentState::Rejected: return concluded(ExecStatus::succeeded, verdict_effect, "rejected");
	case AssignmentState::Failed: break;
	}
	if (delivered(TaskOutcome::Failed)) return concluded(ExecStatus::failed, Effect::unknown, "agent-failed");
	//断ったランナーには渡し直さないので、断った数が貸出の数と同じなら誰も始めていない
	if (!view.verdict && std::ssize(view.declined_by) == view.attempts) return concluded(ExecStatus::failed, Effect::none, "no-runner-accepted");
	return {std::nullopt, "貸出が期限切れになり、結果が届いていない"};
}

} // namespace

Json agent_runs_catalog() { return lapilli::json::parse(kCatalog); }

AgentRuns::AgentRuns(lapilli::sqlite::Database db, AgentRunsDeps deps) : db_(std::move(db)), deps_(std::move(deps)) {
	if (deps_.ledger == nullptr || !deps_.brief) throw std::invalid_argument("agent runs: ledger and brief are required");
	if (!deps_.now) deps_.now = shared::now_ms;
	if (!deps_.new_id) deps_.new_id = [](std::string_view prefix) { return std::string(prefix) + "-" + shared::random_uuid(); };
	auto catalog = parse_catalog(agent_runs_catalog());
	if (!catalog) throw std::logic_error("agent runs: " + catalog.error().text());
	catalog_ = std::move(*catalog);
	epoch_ = shared::random_uuid();
	db_.exec(kAgentRunsSchema);
}

AgentRuns::Row AgentRuns::read_row(const lapilli::sqlite::Statement& s) {
	Row row;
	row.execution = s.column_text(0);
	row.kick = s.column_text(1);
	row.attempt = s.column_int64(2);
	row.input_hash = s.column_text(3);
	row.pin = s.column_text(4);
	row.ledger_epoch = s.column_text(5);
	row.task_id = s.column_optional<std::string>(6);
	row.ledger_mark = s.column_text(7);
	const auto status = parse_exec_status(s.column_text(8));
	const auto effect = parse_effect(s.column_text(10));
	if (!status || !effect) throw std::runtime_error("agent runs: broken row");
	row.status = *status;
	row.seq = s.column_int64(9);
	row.effect = *effect;
	row.accepted_at = s.column_int64(11);
	row.started_at = s.column_optional<std::int64_t>(12);
	row.observed_at = s.column_int64(13);
	if (const auto text = s.column_optional<std::string>(14)) {
		auto result = parse_result(lapilli::json::parse(*text), "result");
		if (!result) throw std::runtime_error("agent runs: broken result");
		row.result = std::move(*result);
	}
	row.summary = s.column_optional<std::string>(15);
	row.result_url = s.column_optional<std::string>(16);
	return row;
}

std::optional<AgentRuns::Row> AgentRuns::find(std::string_view where, const std::vector<std::string>& args) {
	auto stmt = db_.prepare("SELECT execution, kick, attempt, input_hash, pin, ledger_epoch, task_id, ledger_mark, status, seq, effect, accepted_at, "
							"started_at, observed_at, result, summary, result_url FROM ana_agent_runs WHERE " + std::string(where));
	int index = 0;
	for (const auto& arg : args) stmt.bind(++index, arg);
	return stmt.first(read_row);
}

std::optional<AgentRuns::Row> AgentRuns::find_attempt(const Context& ctx, const std::string& idem, std::int64_t attempt) {
	return find("tenant = ? AND project = ? AND idem = ? AND attempt = CAST(? AS INTEGER)", {ctx.tenant, ctx.project, idem, std::to_string(attempt)});
}

Snapshot AgentRuns::snapshot_of(const Row& row) {
	Snapshot out;
	out.execution = row.execution;
	out.status = row.status;
	out.seq = row.seq;
	out.observed_at = row.observed_at;
	out.effect = row.effect;
	if (row.result) out.result_id = row.result->id;
	return out;
}

CallResult<ExecuteReply> AgentRuns::reply_of(const Found& found) {
	if (found.unknown) return std::unexpected(unknown(*found.unknown));
	return replied(ExecuteReply{snapshot_of(found.row), found.row.result});
}

void AgentRuns::save(const Row& row) {
	auto stmt = db_.prepare("UPDATE ana_agent_runs SET ledger_mark = ?, status = ?, seq = ?, effect = ?, started_at = ?, observed_at = ?, result = ?, "
							"summary = ?, result_url = ? WHERE execution = ? AND result IS NULL");
	const auto result = row.result ? std::optional(lapilli::json::stringify(to_json(*row.result))) : std::nullopt;
	stmt.bind_all(row.ledger_mark, name_of(row.status), row.seq, name_of(row.effect), row.started_at, row.observed_at, result, row.summary,
		row.result_url, row.execution);
	stmt.run();
}

AgentRuns::Found AgentRuns::refresh(Row row) {
	if (row.result) return {std::move(row), std::nullopt};
	const auto view = row.ledger_epoch == epoch_ && row.task_id ? deps_.ledger->get(*row.task_id) : std::nullopt;
	if (!view) return {std::move(row), "頼んだ作業が台帳に見当たらず (Cc の再起動など)、どうなったか確かめられない"};
	const auto reading = read_ledger(*view);
	if (mark_of(*view) == row.ledger_mark) return {std::move(row), reading.unknown};
	const auto now = deps_.now();
	row.ledger_mark = mark_of(*view);
	row.seq += 1;
	row.observed_at = now;
	//待ち行列に戻っても着手前には戻さない
	if (view->attempts > 0 || view->verdict) {
		row.status = ExecStatus::running;
		if (!row.started_at) row.started_at = now;
	}
	if (const auto& conclusion = reading.conclusion) {
		row.status = conclusion->status;
		row.effect = conclusion->effect;
		Result result;
		result.id = deps_.new_id("res");
		result.kick = row.kick;
		result.attempt = row.attempt;
		result.status = conclusion->status;
		result.started_at = row.started_at.value_or(row.accepted_at);
		result.finished_at = now;
		result.effect = conclusion->effect;
		if (conclusion->status == ExecStatus::succeeded) {
			result.outcome = conclusion->name;
			result.refs = Json{{"task", *row.task_id}};
		} else {
			result.error = Problem{conclusion->name, catalog_.action(kAgentTaskRun)->failure(conclusion->name)->retryable, std::nullopt};
		}
		row.result = std::move(result);
		if (view->result) {
			row.summary = view->result->summary;
			row.result_url = view->result->result_url;
		} else if (view->verdict) {
			row.summary = view->verdict->reason;
		}
	}
	save(row);
	return {std::move(row), reading.unknown};
}

std::expected<AgentRuns::Found, CallFailure> AgentRuns::locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution) {
	auto row = find("tenant = ? AND project = ? AND kick = ?", {ctx.tenant, ctx.project, target.kick});
	if (!row || row->attempt != target.attempt) return std::unexpected(refused(ErrorCode::not_found, "受け付けた記録がない"));
	if (row->pin != lapilli::json::stringify(to_json(target.pin))) return std::unexpected(refused(ErrorCode::pin_mismatch, "受け付けたときの宣言と違う"));
	if (execution && *execution != row->execution) return std::unexpected(refused(ErrorCode::precondition_failed, "execution が違う"));
	return refresh(std::move(*row));
}

CallResult<DescribeReply> AgentRuns::describe(const DescribeRequest& request, const CallAuth&) {
	if (request.service != catalog_.service) return std::unexpected(refused(ErrorCode::not_found, "このサービスの宣言は無い"));
	if (request.wanted_rev && *request.wanted_rev != catalog_.decl_rev) return std::unexpected(refused(ErrorCode::version_unsupported, "その版の宣言は扱っていない"));
	return replied(DescribeReply{catalog_.raw, catalog_.decl_rev});
}

//初回の受付の条件。通れば brief に依頼の本文を入れる
std::optional<CallFailure> AgentRuns::refuse_new(const ExecuteRequest& request, std::string& brief) {
	const auto& action = *catalog_.action(kAgentTaskRun);
	if (request.target.pin.contract_version != 1) return refused(ErrorCode::version_unsupported, "対応していない契約の版");
	if (const auto error = check_values(action.needs, request.args, "args")) return refused(ErrorCode::invalid_argument, error->text());
	const Pin current{catalog_.service, action.subject, action.version, catalog_.revision, catalog_.decl_rev, 1};
	if (request.target.pin != current) return refused(ErrorCode::pin_mismatch, "今の宣言と違う");
	if (deps_.now() > request.accept_by) return refused(ErrorCode::expired, "受付の期限を過ぎている");
	if (request.target.attempt > action.exec.max_attempts) return refused(ErrorCode::precondition_failed, "試行の上限を超えている");
	if (request.target.attempt > 1) {
		const auto previous = find_attempt(request.ctx, request.idem, request.target.attempt - 1);
		const bool may_retry = previous && previous->kick == request.previous_kick && previous->result && previous->result->error
			&& previous->result->error->retryable && previous->effect == Effect::none;
		if (!may_retry) return refused(ErrorCode::precondition_failed, "直前の試行が、効果なしで再試行できる失敗と確かめられない");
	}
	const auto text = deps_.brief(request.ctx.tenant, request.ctx.project, request.args.at("brief").get<std::string>());
	if (!text || Json(lapilli::crypto::sha256_hex(*text)) != request.args.at("brief-hash")) {
		return refused(ErrorCode::precondition_failed, "依頼の本文が無いか、固定した版と違う");
	}
	brief = lapilli::text::js_trim(*text);
	if (brief.empty() || lapilli::text::js_length(brief) > kMaxBriefLetters) return refused(ErrorCode::precondition_failed, "依頼の本文が空か、長すぎる");
	return std::nullopt;
}

CallResult<ExecuteReply> AgentRuns::accept(const ExecuteRequest& request, std::string brief) {
	Row row;
	row.execution = deps_.new_id("exec");
	row.accepted_at = deps_.now();
	auto insert = db_.prepare("INSERT INTO ana_agent_runs (execution, tenant, project, idem, attempt, kick, input_hash, pin, ledger_epoch, ledger_mark, "
							  "status, seq, effect, accepted_at, observed_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'queued/review', 'accepted', 1, 'none', ?, ?)");
	insert.bind_all(row.execution, request.ctx.tenant, request.ctx.project, request.idem, request.target.attempt, request.target.kick, request.input_hash,
		lapilli::json::stringify(to_json(request.target.pin)), epoch_, row.accepted_at, row.accepted_at);
	insert.run();

	//ここから先で落ちた・投げたら、行は task_id の無いまま残り「不明」になる (台帳へ渡ったかを決めつけない)
	federation::SubmitTaskInput input;
	input.project = request.ctx.project;
	input.provider = request.args.at("provider").get<std::string>();
	input.data_class = federation::parse_data_class(request.args.at("data-class").get<std::string>()).value();
	input.untrusted_input = request.args.at("untrusted-input").get<bool>();
	input.brief = std::move(brief);
	const auto task = deps_.ledger->submit(input);
	auto link = db_.prepare("UPDATE ana_agent_runs SET task_id = ? WHERE execution = ?");
	link.bind_all(task.task_id, row.execution);
	link.run();
	return reply_of(refresh(find("execution = ?", {row.execution}).value()));
}

CallResult<ExecuteReply> AgentRuns::execute(const ExecuteRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<ExecuteReply> {
		const std::lock_guard lock(mutex_);
		const auto conflict = [](const char* message) { return std::unexpected(refused(ErrorCode::idem_conflict, message)); };
		//受け付け済みの照合は、期限や前提の検査より先 (同じ依頼の再受信は、期限の後でも記録を返す)
		if (find("tenant = ? AND project = ? AND idem = ? AND input_hash <> ?", {request.ctx.tenant, request.ctx.project, request.idem, request.input_hash})) {
			return conflict("同じ idem で違う内容");
		}
		if (auto known = find_attempt(request.ctx, request.idem, request.target.attempt)) {
			//同じ試行の別の kick は、受付が不明なまま出し直された依頼だけ。前の kick の記録を返す
			if (known->kick != request.target.kick && known->kick != request.previous_kick) return conflict("同じ試行を別の kick で受け付けている");
			return reply_of(refresh(std::move(*known)));
		}
		if (find("tenant = ? AND project = ? AND kick = ?", {request.ctx.tenant, request.ctx.project, request.target.kick})) {
			return conflict("kick が別の依頼に使われている");
		}
		std::string brief;
		if (auto failure = refuse_new(request, brief)) return std::unexpected(std::move(*failure));
		return accept(request, std::move(brief));
	});
}

CallResult<Snapshot> AgentRuns::get_status(const GetStatusRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<Snapshot> {
		const std::lock_guard lock(mutex_);
		const auto found = locate(request.ctx, request.target, request.execution);
		if (!found) return std::unexpected(found.error());
		if (found->unknown) return std::unexpected(unknown(*found->unknown));
		if (request.min_seq && found->row.seq < *request.min_seq) return std::unexpected(refused(ErrorCode::not_ready, "まだその版まで進んでいない", true));
		return replied(snapshot_of(found->row));
	});
}

CallResult<ExecuteReply> AgentRuns::get_result(const GetResultRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<ExecuteReply> {
		const std::lock_guard lock(mutex_);
		const auto found = locate(request.ctx, request.target, request.execution);
		if (!found) return std::unexpected(found.error());
		if (found->unknown) return std::unexpected(unknown(*found->unknown));
		if (!found->row.result) return std::unexpected(refused(ErrorCode::not_ready, "まだ終わっていない", true));
		if (request.result_id && request.result_id != found->row.result->id) return std::unexpected(refused(ErrorCode::precondition_failed, "resultId が違う"));
		return reply_of(*found);
	});
}

CallResult<CancelReply> AgentRuns::cancel(const CancelRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<CancelReply> {
		const std::lock_guard lock(mutex_);
		const auto found = locate(request.ctx, request.target, request.execution);
		if (!found) return std::unexpected(found.error());
		if (deps_.now() > request.valid_until) return std::unexpected(refused(ErrorCode::stale_cancel, "取消の期限を過ぎている"));
		if (!found->row.result) return std::unexpected(refused(ErrorCode::cancel_unsupported, "台帳に、頼んだ作業を止める口が無い"));
		return replied(CancelReply{CancelDisposition::already_terminal, snapshot_of(found->row)});
	});
}

std::size_t AgentRuns::sync() {
	const std::lock_guard lock(mutex_);
	std::vector<std::string> open;
	auto stmt = db_.prepare("SELECT execution FROM ana_agent_runs WHERE result IS NULL AND ledger_epoch = ?");
	stmt.bind_all(epoch_);
	stmt.for_each([&open](const lapilli::sqlite::Statement& s) { open.push_back(s.column_text(0)); });
	std::size_t changed = 0;
	for (const auto& execution : open) {
		auto row = find("execution = ?", {execution}).value();
		const auto before = row.seq;
		if (refresh(std::move(row)).row.seq != before) ++changed;
	}
	return changed;
}

std::optional<AgentRunView> AgentRuns::view(const std::string& execution) {
	const std::lock_guard lock(mutex_);
	auto row = find("execution = ?", {execution});
	if (!row) return std::nullopt;
	auto found = refresh(std::move(*row));
	return AgentRunView{snapshot_of(found.row), found.row.task_id, found.unknown, found.row.summary, found.row.result_url};
}

std::vector<AgentSession> AgentRuns::agent_sessions_for(const std::string& execution) {
	std::vector<AgentSession> out;
	if (deps_.observations == nullptr) return out;
	std::optional<std::string> task_id;
	{
		const std::lock_guard lock(mutex_);
		if (const auto row = find("execution = ?", {execution})) task_id = row->task_id;
	}
	if (!task_id) return out;
	const auto now = deps_.now();
	for (const auto& site : deps_.observations->view(now)) {
		for (const auto& [seen, received_at] : site.entries) {
			if (!std::ranges::contains(seen.task_keys, *task_id)) continue;
			const bool stale = now - received_at > nexus::kStaleAfterMs;
			out.push_back({site.site_id, seen.native_session_id, seen.provider, seen.state, seen.observed_at, stale, seen.pr_url});
		}
	}
	return out;
}

} // namespace concordia::ana
