// Domain: ana-engine
#include "ana/connect/agent_tasks.hpp"

#include <lapilli/text.hpp>

#include <concepts>
#include <stdexcept>

namespace concordia::ana {

namespace {

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS ana_agent_tasks (
  execution   TEXT PRIMARY KEY,
  tenant      TEXT NOT NULL,
  project     TEXT NOT NULL,
  idem        TEXT NOT NULL,
  attempt     INTEGER NOT NULL,
  kick        TEXT NOT NULL,
  input_hash  TEXT NOT NULL,
  pin         TEXT NOT NULL,
  run         TEXT NOT NULL,
  asked       TEXT NOT NULL,
  instruction TEXT,
  mark        TEXT NOT NULL,
  note        TEXT NOT NULL,
  cancel_id   TEXT,
  status      TEXT NOT NULL,
  seq         INTEGER NOT NULL,
  effect      TEXT NOT NULL,
  accepted_at INTEGER NOT NULL,
  started_at  INTEGER,
  observed_at INTEGER NOT NULL,
  result      TEXT,
  UNIQUE (tenant, project, kick),
  UNIQUE (tenant, project, idem, attempt)
);
)SQL";

constexpr const char* kCatalog = R"JSON({
  "schema": "1.0.0",
  "service": "agent-instructions",
  "revision": 1,
  "summary": "外のエージェントに、文で仕事を頼む",
  "answers": [{
    "subject": "agent-task.request",
    "version": "1.0.0",
    "summary": "外のエージェントに文で頼み、返事を待つ",
    "needs": {
      "agent": {"type": "enum", "values": ["dots", "duet", "gemini", "grok", "muse"], "required": true},
      "item": {"type": "id", "required": false},
      "previous": {"type": "id", "required": false},
      "task": {"type": "text", "required": true}
    },
    "outcomes": [{"name": "answered", "gives": {"reply": {"type": "id", "required": true}}, "touches": []}],
    "errors": [
      {"name": "no-reply", "retryable": false, "effect": "committed", "recovery": "correct"},
      {"name": "not-allowed", "retryable": false, "effect": "none", "recovery": "correct"},
      {"name": "not-received", "retryable": true, "effect": "none", "recovery": "retry"},
      {"name": "previous-too-long", "retryable": false, "effect": "none", "recovery": "correct"},
      {"name": "task-failed", "retryable": false, "effect": "committed", "recovery": "correct"}
    ],
    "events": [],
    "exec": {
      "mode": "job", "effect": "write", "dedupe": "durable", "cancel": "cooperative", "waitMs": 1000, "timeoutMs": 86400000,
      "heartbeatMs": 300000, "retainMs": 7776000000, "maxAttempts": 3, "via": "relay", "report": "self"
    },
    "auth": {"actor": "service", "scopes": ["agent-task.request"], "resource": ["project", "agent"], "approval": "none"},
    "lifecycle": {"state": "active"}
  }],
  "asks": [], "tells": [], "hears": [], "machines": []
})JSON";

//指令ブリッジの欄の上限 (spec/feature/agent-instructions-bridge.md)。文字は JS の長さ、params は JSON のバイト
constexpr std::size_t kMaxTitle = 200;
constexpr std::size_t kMaxBody = 4000;
constexpr std::size_t kMaxParams = 8000;
constexpr std::int64_t kDayMs = 86'400'000;

const std::string kUnreceived = "受け取られないまま期限が来たので、Concordia が閉じた";
const std::string kUnanswered = "期限までに返事が無いので、Concordia が閉じた";
const std::string kWithdrawn = "頼んだ側が取り消したので、Concordia が閉じた";

CallFailure refused(ErrorCode code, std::string message, bool retryable = false) { return {CallFailure::Kind::refused, code, retryable, std::move(message), {}}; }

template <class T>
Replied<T> replied(T data) {
	Replied<T> out;
	out.data = std::move(data);
	return out;
}
//表を読み書きできなかったときは、断ったとも失敗したとも言わない
template <std::invocable F>
auto guarded(F&& work) -> decltype(work()) {
	try {
		return work();
	} catch (const std::exception&) {
		return std::unexpected(CallFailure{CallFailure::Kind::unreachable, ErrorCode::unavailable, false, "指令の記録を読み書きできない", {}});
	}
}

struct Words {
	std::string title;
	std::string body;
};
//1 行目を題、残りを本文にする。1 行だけなら、題と本文が同じ文になる
Words words_of(const std::string& text) {
	const auto trimmed = lapilli::text::js_trim(text);
	const auto cut = trimmed.find('\n');
	if (cut == std::string::npos) return {trimmed, trimmed};
	return {lapilli::text::js_trim(trimmed.substr(0, cut)), lapilli::text::js_trim(trimmed.substr(cut + 1))};
}

std::string text_in(const Json& row, const char* key) {
	const auto found = row.find(key);
	return found != row.end() && found->is_string() ? found->get<std::string>() : std::string();
}
Json detail_in(const Json& row) { return lapilli::json::try_parse(text_in(row, "result_detail")).value_or(Json(nullptr)); }
bool closed_here(const Json& row) {
	const auto detail = detail_in(row);
	return detail.is_object() && detail.value("closed_by", Json()) == Json("concordia");
}

} // namespace

Json agent_tasks_catalog() { return lapilli::json::parse(kCatalog); }

std::string agent_task_problem(const std::string& text) {
	const auto words = words_of(text);
	if (words.title.empty()) return "文が空";
	if (const auto size = lapilli::text::js_length(words.title); size > kMaxTitle) return "1 行目 (題) が " + std::to_string(size) + " 文字。" + std::to_string(kMaxTitle) + " 文字まで";
	if (const auto size = lapilli::text::js_length(words.body); size > kMaxBody) return "本文が " + std::to_string(size) + " 文字。" + std::to_string(kMaxBody) + " 文字まで";
	return {};
}

AgentTasks::AgentTasks(lapilli::sqlite::Database db, AgentTasksDeps deps) : db_(std::move(db)), deps_(std::move(deps)) {
	if (deps_.inbox == nullptr || !deps_.owner_started || !deps_.place_of || !deps_.text_of || !deps_.now || !deps_.new_id) throw std::invalid_argument("agent tasks: a dependency is missing");
	auto catalog = parse_catalog(agent_tasks_catalog());
	if (!catalog) throw std::logic_error("agent tasks: " + catalog.error().text());
	catalog_ = std::move(*catalog);
	db_.exec(kSchema);
}

AgentTasks::Row AgentTasks::read_row(const lapilli::sqlite::Statement& s) {
	Row row;
	row.execution = s.column_text(0);
	row.project = s.column_text(1);
	row.run = s.column_text(2);
	row.kick = s.column_text(3);
	row.attempt = s.column_int64(4);
	row.pin = s.column_text(5);
	row.order = s.column_text(6);
	row.instruction = s.column_optional<std::string>(7);
	row.mark = s.column_text(8);
	row.note = s.column_text(9);
	row.cancel_id = s.column_optional<std::string>(10);
	const auto status = parse_exec_status(s.column_text(11));
	const auto effect = parse_effect(s.column_text(13));
	if (!status || !effect) throw std::runtime_error("agent tasks: broken row");
	row.status = *status;
	row.seq = s.column_int64(12);
	row.effect = *effect;
	row.accepted_at = s.column_int64(14);
	row.started_at = s.column_optional<std::int64_t>(15);
	row.observed_at = s.column_int64(16);
	if (const auto body = s.column_optional<std::string>(17)) {
		auto result = parse_result(lapilli::json::parse(*body), "result");
		if (!result) throw std::runtime_error("agent tasks: broken result");
		row.result = std::move(*result);
	}
	return row;
}

std::optional<AgentTasks::Row> AgentTasks::find(std::string_view where, const std::vector<std::string>& args) {
	auto stmt = db_.prepare("SELECT execution, project, run, kick, attempt, pin, asked, instruction, mark, note, cancel_id, status, seq, effect, accepted_at, started_at, observed_at, result "
							"FROM ana_agent_tasks WHERE " + std::string(where));
	int index = 0;
	for (const auto& arg : args) stmt.bind(++index, arg);
	return stmt.first(read_row);
}

Snapshot AgentTasks::snapshot_of(const Row& row) {
	Snapshot out;
	out.execution = row.execution;
	out.status = row.status;
	out.seq = row.seq;
	out.observed_at = row.observed_at;
	out.effect = row.effect;
	out.cancel_pending = row.cancel_id && !row.result;
	if (row.result) out.result_id = row.result->id;
	return out;
}

CallResult<ExecuteReply> AgentTasks::reply_of(const Row& row) { return replied(ExecuteReply{snapshot_of(row), row.result}); }

void AgentTasks::save(const Row& row) {
	auto stmt = db_.prepare("UPDATE ana_agent_tasks SET instruction = ?, mark = ?, note = ?, cancel_id = ?, status = ?, seq = ?, effect = ?, started_at = ?, observed_at = ?, result = ? "
							"WHERE execution = ? AND result IS NULL");
	const auto result = row.result ? std::optional(lapilli::json::stringify(to_json(*row.result))) : std::nullopt;
	stmt.bind_all(row.instruction, row.mark, row.note, row.cancel_id, name_of(row.status), row.seq, name_of(row.effect), row.started_at, row.observed_at, result, row.execution);
	stmt.run();
}

void AgentTasks::step(Row& row, const std::string& mark, std::string note) const {
	row.mark = mark;
	row.note = std::move(note);
	row.seq += 1;
	row.observed_at = deps_.now();
}

void AgentTasks::conclude(Row& row, ExecStatus status, Effect effect, const std::string& name) const {
	row.status = status;
	row.effect = effect;
	Result result;
	result.id = deps_.new_id("res");
	result.kick = row.kick;
	result.attempt = row.attempt;
	result.status = status;
	result.started_at = row.started_at.value_or(row.accepted_at);
	result.finished_at = row.observed_at;
	result.effect = effect;
	if (status == ExecStatus::succeeded) {
		result.outcome = name;
		result.refs = Json{{"reply", row.execution}};
	} else if (status == ExecStatus::cancelled) {
		result.cancel_id = row.cancel_id;
	} else {
		result.error = Problem{name, catalog_.action(kTaskRequest)->failure(name)->retryable, std::nullopt};
	}
	row.result = std::move(result);
}

AgentTasks::Row AgentTasks::refresh(Row row) {
	if (row.result) return row;
	const auto order = lapilli::json::parse(row.order);
	const auto agent = order.at("agent").get<std::string>();
	auto& inbox = *deps_.inbox;
	if (!row.instruction) {
		//渡す前に取り消されたか、落ちる前に作ってあったかを、先に鍵で確かめる
		if (row.cancel_id) row.instruction = inbox.find_key(order.at("params").at("dedupe_key").get<std::string>());
		if (row.cancel_id && !row.instruction) {
			step(row, "withdrawn", "渡す前に取り消した");
			conclude(row, ExecStatus::cancelled, Effect::none, {});
			save(row);
			return row;
		}
		if (!row.instruction) row.instruction = inbox.register_once({agent, order.at("title").get<std::string>(), order.at("body").get<std::string>(), order.at("params"), {}}).id;
		save(row);
	}
	auto seen = inbox.row(*row.instruction);
	if (!seen) throw std::runtime_error("agent tasks: the instruction is gone");
	const auto waited = deps_.now() - row.accepted_at;
	const auto open = [&seen] { return text_in(*seen, "status") == "pending" || text_in(*seen, "status") == "acked"; };
	if (text_in(*seen, "status") == "acked" && !row.started_at) row.started_at = deps_.now();
	//閉じるのは、指令の表が今も受け取り待ちだと言うときだけ。すれ違いで受け取られていれば、読み直した様子に従う
	bool changed = false;
	if (open() && row.cancel_id) changed = inbox.close_pending(*row.instruction, kWithdrawn);
	else if (open() && !row.started_at && waited >= kTaskReceiveMs) changed = inbox.close_pending(*row.instruction, kUnreceived);
	if (!changed && open() && waited >= kTaskReplyMs) changed = inbox.close(*row.instruction, kUnanswered);
	if (changed) seen = inbox.row(*row.instruction);

	const auto status = text_in(*seen, "status");
	const auto mark = status + (row.cancel_id ? "/cancel" : "");
	if (mark == row.mark) return row;
	if (status != "pending" && !row.started_at && !closed_here(*seen)) row.started_at = deps_.now();
	const auto effect = row.started_at ? Effect::committed : Effect::none;
	if (status == "pending") {
		step(row, mark, row.started_at ? agent + " から返事が無いので、もう一度受け取るのを待っている" : agent + " が受け取るのを待っている");
	} else if (status == "acked") {
		row.status = ExecStatus::running;
		step(row, mark, row.cancel_id ? agent + " はもう受け取っているので、終わりを待っている" : agent + " が受け取り、進めている");
	} else if (status == "done") {
		step(row, mark, agent + " から返事が来た");
		conclude(row, ExecStatus::succeeded, Effect::committed, "answered");
	} else if (!closed_here(*seen)) {
		step(row, mark, agent + " が、できなかったと返した");
		conclude(row, ExecStatus::failed, Effect::committed, "task-failed");
	} else if (row.cancel_id) {
		step(row, mark, row.started_at ? "途中で取り消した" : agent + " が受け取る前に取り消した");
		conclude(row, ExecStatus::cancelled, effect, {});
	} else if (row.started_at) {
		step(row, mark, agent + " は受け取ったが、期限までに返事が無い");
		conclude(row, ExecStatus::failed, effect, "no-reply");
	} else {
		step(row, mark, agent + " が、12 時間たっても受け取らなかった");
		conclude(row, ExecStatus::failed, effect, "not-received");
	}
	save(row);
	return row;
}

std::expected<AgentTasks::Row, CallFailure> AgentTasks::locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution) {
	auto row = find("tenant = ? AND project = ? AND kick = ?", {ctx.tenant, ctx.project, target.kick});
	if (!row || row->attempt != target.attempt) return std::unexpected(refused(ErrorCode::not_found, "受け付けた記録がない"));
	if (row->pin != lapilli::json::stringify(to_json(target.pin))) return std::unexpected(refused(ErrorCode::pin_mismatch, "受け付けたときの宣言と違う"));
	if (execution && *execution != row->execution) return std::unexpected(refused(ErrorCode::precondition_failed, "execution が違う"));
	return refresh(std::move(*row));
}

CallResult<DescribeReply> AgentTasks::describe(const DescribeRequest& request, const CallAuth&) {
	if (request.service != catalog_.service) return std::unexpected(refused(ErrorCode::not_found, "このサービスの宣言は無い"));
	if (request.wanted_rev && *request.wanted_rev != catalog_.decl_rev) return std::unexpected(refused(ErrorCode::version_unsupported, "その版の宣言は扱っていない"));
	return replied(DescribeReply{catalog_.raw, catalog_.decl_rev});
}

std::optional<CallFailure> AgentTasks::refuse_new(const ExecuteRequest& request) {
	const auto& action = *catalog_.action(kTaskRequest);
	if (request.target.pin.contract_version != 1) return refused(ErrorCode::version_unsupported, "対応していない契約の版");
	if (const auto error = check_values(action.needs, request.args, "args")) return refused(ErrorCode::invalid_argument, error->text());
	if (request.target.pin != Pin{catalog_.service, action.subject, action.version, catalog_.revision, catalog_.decl_rev, 1}) return refused(ErrorCode::pin_mismatch, "今の宣言と違う");
	if (deps_.now() > request.accept_by) return refused(ErrorCode::expired, "受付の期限を過ぎている");
	if (request.target.attempt > action.exec.max_attempts) return refused(ErrorCode::precondition_failed, "試行の上限を超えている");
	if (request.target.attempt == 1) return std::nullopt;
	const auto previous = find("tenant = ? AND project = ? AND idem = ? AND attempt = CAST(? AS INTEGER)",
		{request.ctx.tenant, request.ctx.project, request.idem, std::to_string(request.target.attempt - 1)});
	if (previous && previous->kick == request.previous_kick && previous->result && previous->result->error && previous->result->error->retryable) return std::nullopt;
	return refused(ErrorCode::precondition_failed, "直前の試行が、受け取られなかったと確かめられない");
}

std::expected<AgentTasks::Order, CallFailure> AgentTasks::order_of(const ExecuteRequest& request, const session_runs::WorkflowAttempt& place, const std::string& execution) {
	const auto& args = request.args;
	const auto text = deps_.text_of(request.target.kick, args.at("task"));
	if (!text) return std::unexpected(refused(ErrorCode::precondition_failed, "頼みの文が、この実行の定義に無い"));
	if (const auto problem = agent_task_problem(*text); !problem.empty()) return std::unexpected(refused(ErrorCode::invalid_argument, "頼みの文を渡せない: " + problem));
	const auto words = words_of(*text);
	const auto agent = args.at("agent").get<std::string>();
	Json params = {{"dedupe_key", "ana:" + execution}, {"run", place.run}, {"step", place.node}, {"attempt", place.attempt}};
	if (args.contains("item")) params["item"] = args.at("item");
	Order out;
	if (args.contains("previous")) {
		//渡してよいのは、同じ実行で返ってきた返事だけ
		const auto from = find("execution = ? AND tenant = ? AND project = ? AND run = ?", {args.at("previous").get<std::string>(), request.ctx.tenant, request.ctx.project, place.run});
		const auto answer = from ? read_reply(*from) : std::nullopt;
		if (!answer) return std::unexpected(refused(ErrorCode::precondition_failed, "前の返事が、この実行の物ではないか、もう残っていない"));
		params["previous"] = {{"title", answer->title}, {"summary", answer->summary}, {"detail", answer->detail}};
		if (const auto size = lapilli::json::stringify(params).size(); size > kMaxParams) {
			//短くして渡すと、書く側が欠けに気付けない
			params.erase("previous");
			out.failure = "previous-too-long";
			out.refused = "前の返事が長くて渡せない (" + std::to_string(size) + " バイト、" + std::to_string(kMaxParams) + " バイトまで)";
		}
	}
	out.body = {{"agent", agent}, {"title", words.title}, {"body", words.body}, {"params", std::move(params)}};
	const auto deny = [&out](std::string why) {
		out.failure = "not-allowed";
		out.refused = std::move(why);
	};
	if (!deps_.rules.agents.contains(agent)) deny(agent + " に頼むことは、設定で開いていない");
	else if (!deps_.owner_started(request.origin.run)) deny("持ち主が始めた実行ではない");
	else {
		auto count = db_.prepare("SELECT count(*) FROM ana_agent_tasks WHERE accepted_at > ? AND (instruction IS NOT NULL OR result IS NULL)");
		count.bind_all(deps_.now() - kDayMs);
		const auto made = count.first([](const lapilli::sqlite::Statement& s) { return s.column_int64(0); }).value_or(0);
		if (made >= deps_.rules.max_per_day) deny("24 時間に頼める回数 (" + std::to_string(deps_.rules.max_per_day) + " 回) に達している");
	}
	return out;
}

CallResult<ExecuteReply> AgentTasks::accept(const ExecuteRequest& request) {
	const auto execution = deps_.new_id("exec");
	const auto at = deps_.now();
	const auto place = deps_.place_of(request.target.kick);
	if (!place) return std::unexpected(refused(ErrorCode::precondition_failed, "この働きかけが、どの実行のどの工程の物か分からない"));
	const auto order = order_of(request, *place, execution);
	if (!order) return std::unexpected(order.error());
	auto insert = db_.prepare("INSERT INTO ana_agent_tasks (execution, tenant, project, idem, attempt, kick, input_hash, pin, run, asked, mark, note, status, seq, effect, accepted_at, observed_at) "
							  "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '', '', 'accepted', 1, 'none', ?, ?)");
	insert.bind_all(execution, request.ctx.tenant, request.ctx.project, request.idem, request.target.attempt, request.target.kick, request.input_hash,
		lapilli::json::stringify(to_json(request.target.pin)), place->run, lapilli::json::stringify(order->body), at, at);
	//断る物は、指令を作らないことを同じ書込で決める
	lapilli::sqlite::Transaction guard(db_);
	insert.run();
	auto row = find("execution = ?", {execution}).value();
	if (!order->refused.empty()) {
		step(row, "refused", order->refused);
		conclude(row, ExecStatus::failed, Effect::none, order->failure);
		save(row);
	}
	guard.commit();
	return reply_of(refresh(std::move(row)));
}

CallResult<ExecuteReply> AgentTasks::execute(const ExecuteRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<ExecuteReply> {
		const std::lock_guard lock(mutex_);
		const auto conflict = [](const char* message) { return std::unexpected(refused(ErrorCode::idem_conflict, message)); };
		const std::vector<std::string> same{request.ctx.tenant, request.ctx.project, request.idem};
		if (find("tenant = ? AND project = ? AND idem = ? AND input_hash <> ?", {same[0], same[1], same[2], request.input_hash})) return conflict("同じ idem で違う内容");
		if (auto known = find("tenant = ? AND project = ? AND idem = ? AND attempt = CAST(? AS INTEGER)", {same[0], same[1], same[2], std::to_string(request.target.attempt)})) {
			if (known->kick != request.target.kick && known->kick != request.previous_kick) return conflict("同じ試行を別の kick で受け付けている");
			return reply_of(refresh(std::move(*known)));
		}
		if (find("tenant = ? AND project = ? AND kick = ?", {same[0], same[1], request.target.kick})) return conflict("kick が別の依頼に使われている");
		if (auto failure = refuse_new(request)) return std::unexpected(std::move(*failure));
		return accept(request);
	});
}

CallResult<Snapshot> AgentTasks::get_status(const GetStatusRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<Snapshot> {
		const std::lock_guard lock(mutex_);
		const auto row = locate(request.ctx, request.target, request.execution);
		if (!row) return std::unexpected(row.error());
		if (request.min_seq && row->seq < *request.min_seq) return std::unexpected(refused(ErrorCode::not_ready, "まだその版まで進んでいない", true));
		return replied(snapshot_of(*row));
	});
}

CallResult<ExecuteReply> AgentTasks::get_result(const GetResultRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<ExecuteReply> {
		const std::lock_guard lock(mutex_);
		const auto row = locate(request.ctx, request.target, request.execution);
		if (!row) return std::unexpected(row.error());
		if (!row->result) return std::unexpected(refused(ErrorCode::not_ready, "まだ終わっていない", true));
		if (request.result_id && request.result_id != row->result->id) return std::unexpected(refused(ErrorCode::precondition_failed, "resultId が違う"));
		return reply_of(*row);
	});
}

CallResult<CancelReply> AgentTasks::cancel(const CancelRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<CancelReply> {
		const std::lock_guard lock(mutex_);
		auto row = locate(request.ctx, request.target, request.execution);
		if (!row) return std::unexpected(row.error());
		if (row->result) return replied(CancelReply{CancelDisposition::already_terminal, snapshot_of(*row)});
		if (deps_.now() > request.valid_until) return std::unexpected(refused(ErrorCode::stale_cancel, "取消の期限を過ぎている"));
		const bool again = row->cancel_id.has_value();
		if (!again) {
			//先に残す。指令を閉じた後に落ちても、誰の取消かが分かる
			row->cancel_id = request.cancel_id;
			row->seq += 1;
			save(*row);
		}
		return replied(CancelReply{again ? CancelDisposition::already_requested : CancelDisposition::requested, snapshot_of(refresh(std::move(*row)))});
	});
}

std::optional<AgentTaskReply> AgentTasks::read_reply(const Row& row) {
	if (!row.instruction) return std::nullopt;
	const auto seen = deps_.inbox->row(*row.instruction);
	if (!seen || (text_in(*seen, "status") != "done" && text_in(*seen, "status") != "failed") || closed_here(*seen)) return std::nullopt;
	return AgentTaskReply{row.run, row.project, text_in(*seen, "agent"), text_in(*seen, "title"), text_in(*seen, "status"), text_in(*seen, "finished_at"), text_in(*seen, "result_summary"), detail_in(*seen)};
}

std::optional<AgentTaskView> AgentTasks::view(const std::string& execution) {
	const std::lock_guard lock(mutex_);
	const auto row = find("execution = ?", {execution});
	return row ? std::optional(AgentTaskView{row->note, row->execution, read_reply(*row).has_value()}) : std::nullopt;
}

std::optional<AgentTaskView> AgentTasks::last_reply(const std::string& tenant, const std::string& project, const std::string& run) {
	const std::lock_guard lock(mutex_);
	const auto row = find("tenant = ? AND project = ? AND run = ? AND json_extract(result, '$.outcome') = 'answered' ORDER BY rowid DESC LIMIT 1", {tenant, project, run});
	return row ? std::optional(AgentTaskView{row->note, row->execution, read_reply(*row).has_value()}) : std::nullopt;
}

std::optional<AgentTaskReply> AgentTasks::reply(const std::string& execution) {
	const std::lock_guard lock(mutex_);
	const auto row = find("execution = ?", {execution});
	return row ? read_reply(*row) : std::nullopt;
}

} // namespace concordia::ana
