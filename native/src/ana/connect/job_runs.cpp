// Domain: ana-engine
#include "ana/connect/job_runs.hpp"

#include <algorithm>
#include <concepts>
#include <map>
#include <stdexcept>

namespace concordia::ana {

namespace {

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS ana_job_runs (
  execution   TEXT PRIMARY KEY,
  tenant      TEXT NOT NULL,
  project     TEXT NOT NULL,
  idem        TEXT NOT NULL,
  attempt     INTEGER NOT NULL,
  kick        TEXT NOT NULL,
  input_hash  TEXT NOT NULL,
  pin         TEXT NOT NULL,
  submission  TEXT NOT NULL,
  wf_run      TEXT NOT NULL,
  wf_node     TEXT NOT NULL,
  wf_attempt  INTEGER NOT NULL,
  request_id  TEXT,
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
  "service": "session-runs",
  "revision": 2,
  "summary": "人が登録した仕事を、実行の台帳を通して 1 回だけ動かす",
  "answers": [{
    "subject": "session-run.start",
    "version": "1.1.0",
    "summary": "登録した仕事を 1 回動かし、終わるまで待つ",
    "needs": {
      "definition": {"type": "id", "required": true},
      "item": {"type": "id", "required": false},
      "operation": {"type": "id", "required": true},
      "previous": {"type": "commit", "required": false},
      "profile": {"type": "id", "required": true},
      "service": {"type": "id", "required": true},
      "target": {"type": "id", "required": true},
      "task": {"type": "text", "required": false},
      "version": {"type": "id", "required": true},
      "workflow": {"type": "id", "required": true}
    },
    "outcomes": [{"name": "finished", "gives": {"answer": {"type": "commit", "required": false}, "request": {"type": "id", "required": true}}, "touches": []}],
    "errors": [
      {"name": "job-failed", "retryable": false, "effect": "committed", "recovery": "correct"},
      {"name": "launch-refused", "retryable": false, "effect": "none", "recovery": "correct"},
      {"name": "not-allowed", "retryable": false, "effect": "none", "recovery": "correct"},
      {"name": "not-started", "retryable": true, "effect": "none", "recovery": "retry"},
      {"name": "start-not-seen", "retryable": false, "effect": "none", "recovery": "correct"},
      {"name": "stopped-elsewhere", "retryable": false, "effect": "committed", "recovery": "correct"}
    ],
    "events": [],
    "exec": {
      "mode": "job", "effect": "write", "dedupe": "durable", "cancel": "cooperative", "waitMs": 1000, "timeoutMs": 86400000,
      "heartbeatMs": 300000, "retainMs": 7776000000, "maxAttempts": 3, "via": "relay", "report": "self"
    },
    "auth": {"actor": "service", "scopes": ["session-run.start"], "resource": ["project", "workflow", "service", "operation"], "approval": "none"},
    "lifecycle": {"state": "active"}
  }],
  "asks": [], "tells": [], "hears": [], "machines": []
})JSON";

CallFailure refused(ErrorCode code, std::string message, bool retryable = false) { return {CallFailure::Kind::refused, code, retryable, std::move(message), {}}; }
CallFailure unknown(std::string message) { return {CallFailure::Kind::unreachable, ErrorCode::unavailable, false, std::move(message), {}}; }

template <class T>
Replied<T> replied(T data) {
	Replied<T> out;
	out.data = std::move(data);
	return out;
}
//台帳か控えの失敗で、受けたか分からないときは、断ったとは言わない
template <std::invocable F>
auto guarded(F&& work) -> decltype(work()) {
	try {
		return work();
	} catch (const std::exception&) {
		return std::unexpected(unknown("実行の台帳を読み書きできない"));
	}
}

std::string text(const Json& body, const char* key) {
	const auto found = body.find(key);
	return found != body.end() && found->is_string() ? found->get<std::string>() : std::string();
}

std::string reason_text(const std::string& reason) {
	static const std::map<std::string_view, std::string_view> known{{"not_owner_request", "持ち主が始めた実行ではない"}, {"workflow_not_registered", "この仕事は登録されていない"},
		{"workflow_disabled", "この仕事は止めてある"}, {"workflow_version_mismatch", "登録の版が変わっている"}, {"workflow_definition_mismatch", "登録の中身が変わっている"},
		{"stopped_after_failures", "続けて失敗したので止まっている"}, {"operation_out_of_scope", "登録に無い操作"}, {"needs_human_decision", "自動で進めてよい操作ではない"},
		{"profile_out_of_scope", "登録に無いプロファイル"}, {"target_out_of_scope", "登録に無い起動先"}, {"input_out_of_scope", "登録に無い入力か、登録が受けない長さの入力"}, {"target_not_registered", "起動先が登録されていない"},
		{"target_not_verified", "起動先がまだ確かめられていない"}, {"not_cloud_eligible", "クラウドへ出してよい証拠が登録に無い"}, {"usage_limit", "起動先の使用量の上限に達している"}, {"same_request_active", "同じ仕事がもう動いている"},
		{"same_request_unknown", "同じ仕事に、結果の分からない物が残っている"}, {"concurrency_limit", "同時に動かせる数の上限"}, {"daily_limit", "1 日の回数の上限"}, {"ledger_halted", "実行の台帳が止まっている"},
		{"launch_timeout", "15 分以内に起動されなかった"}, {"claim_timeout", "起動した後、15 分以内に始まらなかった"}, {"launch_refused:usage_limit", "起動先の使用量の上限で、起動を断られた"},
		{"launch_refused:rejected", "起動先が起動を断った"}, {"launch_refused:unavailable", "起動先に頼めなかった"}, {"product_not_started", "起動はしたが、製品が始まらなかった"},
		{"leftover_processes", "終わったが、動かした物が片付いていない"}, {"cleanup_unknown", "終わったが、片付いたか分からない"}};
	const auto found = known.find(reason);
	return found == known.end() ? reason : std::string(found->second);
}

//答えのファイルを置いた所。人か次の仕事が見に行く先で、だれが書いたかの証明ではない
struct Place {
	std::string commit;
	std::string text;
};
Place place_in(const Json& run) {
	const auto evidence = run.find("evidence");
	if (evidence == run.end() || !evidence->is_object() || !evidence->contains("files")) return {};
	const auto& files = evidence->at("files");
	const auto commit = text(files, "commit");
	return {commit, text(*evidence, "repository") + " " + text(files, "ref") + " " + commit};
}

//その登録が、前の答えの場所を受けるか
bool takes_previous(session_runs::Ledger& ledger, const Json& args) {
	const auto view = ledger.admin_view();
	for (const auto& workflow : view.at("workflows")) {
		if (workflow.at("id") != args.at("workflow")) continue;
		for (const auto& operation : workflow.at("definition").at("operations")) {
			if (operation.at("service") == args.at("service") && operation.at("operation") == args.at("operation")) return std::ranges::contains(operation.at("inputKeys"), Json("previous"));
		}
	}
	return false;
}

} // namespace

std::string task_problem(const std::string& task, bool long_text) {
	if (!long_text && task.size() > session_runs::kMaxInputText) return "この登録が受けるのは " + std::to_string(session_runs::kMaxInputText) + " バイトまで";
	const std::string hash(64, '0');
	const Json trial = {{"schemaVersion", 1}, {"idempotencyKey", "trial"}, {"ledgerEpoch", "trial"}, {"requester", "owner"}, {"workflow", {{"id", "trial"}, {"version", "1"}, {"definitionHash", hash}}},
		{"service", "trial"}, {"operation", "trial"}, {"profile", "trial"}, {"target", "trial"}, {"input", {{"task", task}}}};
	return session_runs::parse_submission(lapilli::json::stringify(trial)).error;
}

Json job_runs_catalog() { return lapilli::json::parse(kCatalog); }

Json job_presets(session_runs::Ledger& ledger) {
	Json out = Json::array();
	const auto view = ledger.admin_view();
	for (const auto& workflow : view.at("workflows")) {
		if (!workflow.at("enabled").get<bool>()) continue;
		const auto& definition = workflow.at("definition");
		for (const auto& operation : definition.at("operations")) {
			if (!operation.at("automatic").get<bool>()) continue;
			for (const auto& profile : operation.at("profiles")) {
				for (const auto& target : operation.at("targets")) {
					const Json with = {{"workflow", workflow.at("id")}, {"version", workflow.at("version")}, {"definition", definition.at("definitionHash")}, {"service", operation.at("service")},
						{"operation", operation.at("operation")}, {"profile", profile}, {"target", target}};
					//定数として書けない値 (Id の形でない物) は、段に入れられない
					if (!std::ranges::all_of(with, [](const Json& value) { return value.is_string() && is_id(value.get_ref<const std::string&>()); })) continue;
					out.push_back({{"name", definition.at("name")}, {"with", with}, {"inputs", operation.at("inputKeys")}, {"textInputs", operation.value("textKeys", Json::array())}});
				}
			}
		}
	}
	return out;
}

JobRuns::JobRuns(lapilli::sqlite::Database db, JobRunsDeps deps) : db_(std::move(db)), deps_(std::move(deps)) {
	if (deps_.ledger == nullptr || !deps_.owner_started || !deps_.place_of || !deps_.text_of || !deps_.now || !deps_.new_id) throw std::invalid_argument("job runs: a dependency is missing");
	auto catalog = parse_catalog(job_runs_catalog());
	if (!catalog) throw std::logic_error("job runs: " + catalog.error().text());
	catalog_ = std::move(*catalog);
	db_.exec(kSchema);
}

JobRuns::Row JobRuns::read_row(const lapilli::sqlite::Statement& s) {
	Row row;
	row.execution = s.column_text(0);
	row.project = s.column_text(1);
	row.kick = s.column_text(2);
	row.attempt = s.column_int64(3);
	row.pin = s.column_text(4);
	row.submission = s.column_text(5);
	row.request_id = s.column_optional<std::string>(6);
	row.mark = s.column_text(7);
	row.note = s.column_text(8);
	row.cancel_id = s.column_optional<std::string>(9);
	const auto status = parse_exec_status(s.column_text(10));
	const auto effect = parse_effect(s.column_text(12));
	if (!status || !effect) throw std::runtime_error("job runs: broken row");
	row.status = *status;
	row.seq = s.column_int64(11);
	row.effect = *effect;
	row.accepted_at = s.column_int64(13);
	row.started_at = s.column_optional<std::int64_t>(14);
	row.observed_at = s.column_int64(15);
	if (const auto body = s.column_optional<std::string>(16)) {
		auto result = parse_result(lapilli::json::parse(*body), "result");
		if (!result) throw std::runtime_error("job runs: broken result");
		row.result = std::move(*result);
	}
	row.place = {s.column_text(17), s.column_text(18), s.column_int64(19)};
	return row;
}

std::optional<JobRuns::Row> JobRuns::find(std::string_view where, const std::vector<std::string>& args) {
	auto stmt = db_.prepare("SELECT execution, project, kick, attempt, pin, submission, request_id, mark, note, cancel_id, status, seq, effect, accepted_at, started_at, observed_at, result, wf_run, wf_node, wf_attempt "
							"FROM ana_job_runs WHERE " + std::string(where));
	int index = 0;
	for (const auto& arg : args) stmt.bind(++index, arg);
	return stmt.first(read_row);
}

Snapshot JobRuns::snapshot_of(const Row& row) {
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

CallResult<ExecuteReply> JobRuns::reply_of(const Found& found) {
	if (found.unknown) return std::unexpected(unknown(*found.unknown));
	return replied(ExecuteReply{snapshot_of(found.row), found.row.result});
}

void JobRuns::save(const Row& row) {
	auto stmt = db_.prepare("UPDATE ana_job_runs SET request_id = ?, mark = ?, note = ?, cancel_id = ?, status = ?, seq = ?, effect = ?, started_at = ?, observed_at = ?, result = ? "
							"WHERE execution = ? AND result IS NULL");
	const auto result = row.result ? std::optional(lapilli::json::stringify(to_json(*row.result))) : std::nullopt;
	stmt.bind_all(row.request_id, row.mark, row.note, row.cancel_id, name_of(row.status), row.seq, name_of(row.effect), row.started_at, row.observed_at, result, row.execution);
	stmt.run();
}

void JobRuns::conclude(Row& row, ExecStatus status, Effect effect, const std::string& name, const std::string& answer) const {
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
		result.refs = Json{{"request", *row.request_id}};
		if (!answer.empty()) result.refs["answer"] = answer;
	} else if (status == ExecStatus::cancelled) {
		result.cancel_id = row.cancel_id;
	} else {
		result.error = Problem{name, catalog_.action(kJobStart)->failure(name)->retryable, std::nullopt};
	}
	row.result = std::move(result);
}

JobRuns::Found JobRuns::refresh(Row row) {
	if (row.result) return {std::move(row), std::nullopt};
	const auto step = [&](const std::string& mark, std::string note) {
		row.mark = mark;
		row.note = std::move(note);
		row.seq += 1;
		row.observed_at = deps_.now();
	};
	std::optional<Json> run;
	if (row.request_id) {
		run = deps_.ledger->find(*row.request_id);
	} else if (row.cancel_id) {
		//台帳に渡す前に取り消された
		step("cancelled", "始める前に取り消した");
		conclude(row, ExecStatus::cancelled, Effect::none, {});
		save(row);
		return {std::move(row), std::nullopt};
	} else {
		auto submission = session_runs::parse_submission(row.submission);
		if (!submission.value) throw std::runtime_error("job runs: broken submission");
		submission.value->workflow_attempt = row.place;
		auto answer = deps_.ledger->submit(*submission.value);
		using Kind = session_runs::SubmitAnswer::Kind;
		if (answer.kind == Kind::Halted) {
			//同じ鍵の要求が無いと確かめた上で断られているので、何も始まっていない
			step("halted", reason_text("ledger_halted"));
			conclude(row, ExecStatus::failed, Effect::none, "not-started");
			save(row);
			return {std::move(row), std::nullopt};
		}
		if (answer.kind == Kind::Recorded || answer.kind == Kind::Duplicate) run = std::move(answer.run);
	}
	if (!run) return {std::move(row), "実行の台帳が戻されたので、始まったか確かめられない"};
	const auto state = text(*run, "state");
	const auto reason = text(*run, "reason");
	const bool resolved = run->at("resolution").is_object();
	const auto conclusion = resolved ? text(run->at("resolution"), "conclusion") : std::string();
	const auto mark = state + "/" + reason + "/" + conclusion;
	const std::optional<std::string> lost = state == "unknown" && !resolved ? std::optional<std::string>("仕事の様子が見えなくなった。実行の台帳で人が結論を書くまで待つ") : std::nullopt;
	if (mark == row.mark && row.request_id) return {std::move(row), lost};
	row.request_id = text(*run, "requestId");
	const bool claimed = run->at("claimedAt").is_string();
	const bool launched = run->at("launchedAt").is_string();
	step(mark, lost ? *lost : !reason.empty() ? reason_text(reason) : state == "reserved" ? "起動役を待っている" : state == "launching" ? "起動している" : state == "running" || state == "claimed" ? "動いている" : "終わった");
	if (claimed) {
		if (row.status == ExecStatus::accepted) row.status = ExecStatus::running;
		if (!row.started_at) row.started_at = row.observed_at;
	}
	//この段の効果は「仕事を 1 回動かしたこと」。片付いたと分かっていれば、失敗でも取消でも効果は定まっている
	const auto touched = claimed ? Effect::committed : Effect::none;
	const bool loose = reason == "leftover_processes" || reason == "cleanup_unknown";
	//起動を許した後は、始まったと見えなくても、相手の側にセッションができているかもしれない。自動で出し直してよいのは、許す前に終わった物だけ
	if (state == "succeeded" || conclusion == "succeeded") conclude(row, ExecStatus::succeeded, Effect::committed, "finished", place_in(*run).commit);
	else if (state == "failed" && !claimed) conclude(row, ExecStatus::failed, Effect::none, "launch-refused");
	else if (state == "failed" || conclusion == "failed") conclude(row, ExecStatus::failed, loose ? Effect::unknown : Effect::committed, "job-failed");
	else if (state == "denied") conclude(row, ExecStatus::failed, Effect::none, "not-allowed");
	else if (state == "expired" || !conclusion.empty()) conclude(row, ExecStatus::failed, Effect::none, launched ? "start-not-seen" : "not-started");
	else if (state == "cancelled" && row.cancel_id) conclude(row, ExecStatus::cancelled, touched, {});
	else if (state == "cancelled") conclude(row, ExecStatus::failed, touched, "stopped-elsewhere");
	save(row);
	return {std::move(row), lost};
}

std::expected<JobRuns::Found, CallFailure> JobRuns::locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution) {
	auto row = find("tenant = ? AND project = ? AND kick = ?", {ctx.tenant, ctx.project, target.kick});
	if (!row || row->attempt != target.attempt) return std::unexpected(refused(ErrorCode::not_found, "受け付けた記録がない"));
	if (row->pin != lapilli::json::stringify(to_json(target.pin))) return std::unexpected(refused(ErrorCode::pin_mismatch, "受け付けたときの宣言と違う"));
	if (execution && *execution != row->execution) return std::unexpected(refused(ErrorCode::precondition_failed, "execution が違う"));
	return refresh(std::move(*row));
}

CallResult<DescribeReply> JobRuns::describe(const DescribeRequest& request, const CallAuth&) {
	if (request.service != catalog_.service) return std::unexpected(refused(ErrorCode::not_found, "このサービスの宣言は無い"));
	if (request.wanted_rev && *request.wanted_rev != catalog_.decl_rev) return std::unexpected(refused(ErrorCode::version_unsupported, "その版の宣言は扱っていない"));
	return replied(DescribeReply{catalog_.raw, catalog_.decl_rev});
}

std::optional<CallFailure> JobRuns::refuse_new(const ExecuteRequest& request) {
	const auto& action = *catalog_.action(kJobStart);
	if (request.target.pin.contract_version != 1) return refused(ErrorCode::version_unsupported, "対応していない契約の版");
	if (const auto error = check_values(action.needs, request.args, "args")) return refused(ErrorCode::invalid_argument, error->text());
	if (request.target.pin != Pin{catalog_.service, action.subject, action.version, catalog_.revision, catalog_.decl_rev, 1}) return refused(ErrorCode::pin_mismatch, "今の宣言と違う");
	if (!is_hash(request.args.at("definition").get_ref<const std::string&>())) return refused(ErrorCode::invalid_argument, "definition は、登録した中身の SHA-256");
	if (deps_.now() > request.accept_by) return refused(ErrorCode::expired, "受付の期限を過ぎている");
	if (request.target.attempt > action.exec.max_attempts) return refused(ErrorCode::precondition_failed, "試行の上限を超えている");
	if (request.target.attempt == 1) return std::nullopt;
	const auto previous = find("tenant = ? AND project = ? AND idem = ? AND attempt = CAST(? AS INTEGER)",
		{request.ctx.tenant, request.ctx.project, request.idem, std::to_string(request.target.attempt - 1)});
	if (previous && previous->kick == request.previous_kick && previous->result && previous->result->error && previous->result->error->retryable) return std::nullopt;
	return refused(ErrorCode::precondition_failed, "直前の試行が、始まらなかったと確かめられない");
}

std::optional<std::string> JobRuns::answer_place(const std::string& run, const Context& ctx, const std::string& commit) {
	auto stmt = db_.prepare("SELECT request_id FROM ana_job_runs WHERE tenant = ? AND project = ? AND wf_run = ? AND json_extract(result, '$.refs.answer') = ? ORDER BY observed_at DESC");
	stmt.bind_all(ctx.tenant, ctx.project, run, commit);
	const auto request = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
	const auto known = request ? deps_.ledger->find(*request) : std::nullopt;
	if (!known) return std::nullopt;
	const auto place = place_in(*known);
	return place.commit == commit ? std::optional(place.text) : std::nullopt;
}

std::expected<Json, CallFailure> JobRuns::input_of(const ExecuteRequest& request, const session_runs::WorkflowAttempt& place) {
	const auto& args = request.args;
	Json input = Json::object();
	if (args.contains("item")) input["item"] = args.at("item");
	if (args.contains("task")) {
		const auto task = deps_.text_of(request.target.kick, args.at("task"));
		if (!task) return std::unexpected(refused(ErrorCode::precondition_failed, "頼みの文が、この実行の定義に無い"));
		//登録ごとの長さは、台帳が登録に照らして決める
		if (const auto problem = task_problem(*task, true); !problem.empty()) return std::unexpected(refused(ErrorCode::invalid_argument, "頼みの文を台帳が受けない: " + problem));
		input["task"] = *task;
	}
	if (args.contains("previous")) {
		const auto from = answer_place(place.run, request.ctx, args.at("previous"));
		if (!from) return std::unexpected(refused(ErrorCode::precondition_failed, "前の答えが、この実行の仕事の物ではない"));
		input["previous"] = *from;
	} else if (takes_previous(*deps_.ledger, args)) {
		//ランナーは、登録にある名前が全部揃っていないと始めない。最初の段には、前の答えが無い
		input["previous"] = "";
	}
	return input;
}

CallResult<ExecuteReply> JobRuns::accept(const ExecuteRequest& request) {
	const auto execution = deps_.new_id("exec");
	const auto at = deps_.now();
	const auto& args = request.args;
	const auto place = deps_.place_of(request.target.kick);
	if (!place) return std::unexpected(refused(ErrorCode::precondition_failed, "この働きかけが、どの実行のどの工程の物か分からない"));
	auto input = input_of(request, *place);
	if (!input) return std::unexpected(std::move(input.error()));
	const Json submission = {{"schemaVersion", 1}, {"idempotencyKey", execution}, {"ledgerEpoch", deps_.ledger->status().epoch},
		{"requester", deps_.owner_started(request.origin.run) ? "owner" : "other"},
		{"workflow", {{"id", args.at("workflow")}, {"version", args.at("version")}, {"definitionHash", args.at("definition")}}}, {"service", args.at("service")}, {"operation", args.at("operation")},
		{"profile", args.at("profile")}, {"target", args.at("target")}, {"input", std::move(*input)}};
	if (const auto parsed = session_runs::parse_submission(lapilli::json::stringify(submission)); !parsed.value) return std::unexpected(refused(ErrorCode::invalid_argument, parsed.error));
	auto insert = db_.prepare("INSERT INTO ana_job_runs (execution, tenant, project, idem, attempt, kick, input_hash, pin, submission, wf_run, wf_node, wf_attempt, mark, note, status, seq, effect, accepted_at, observed_at) "
							  "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, '', '', 'accepted', 1, 'none', ?, ?)");
	insert.bind_all(execution, request.ctx.tenant, request.ctx.project, request.idem, request.target.attempt, request.target.kick, request.input_hash,
		lapilli::json::stringify(to_json(request.target.pin)), lapilli::json::stringify(submission), place->run, place->node, place->attempt, at, at);
	insert.run();
	return reply_of(refresh(find("execution = ?", {execution}).value()));
}

CallResult<ExecuteReply> JobRuns::execute(const ExecuteRequest& request, const CallAuth&) {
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

CallResult<Snapshot> JobRuns::get_status(const GetStatusRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<Snapshot> {
		const std::lock_guard lock(mutex_);
		const auto found = locate(request.ctx, request.target, request.execution);
		if (!found) return std::unexpected(found.error());
		if (found->unknown) return std::unexpected(unknown(*found->unknown));
		if (request.min_seq && found->row.seq < *request.min_seq) return std::unexpected(refused(ErrorCode::not_ready, "まだその版まで進んでいない", true));
		return replied(snapshot_of(found->row));
	});
}

CallResult<ExecuteReply> JobRuns::get_result(const GetResultRequest& request, const CallAuth&) {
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

CallResult<CancelReply> JobRuns::cancel(const CancelRequest& request, const CallAuth&) {
	return guarded([&]() -> CallResult<CancelReply> {
		const std::lock_guard lock(mutex_);
		auto found = locate(request.ctx, request.target, request.execution);
		if (!found) return std::unexpected(found.error());
		if (found->row.result) return replied(CancelReply{CancelDisposition::already_terminal, snapshot_of(found->row)});
		if (deps_.now() > request.valid_until) return std::unexpected(refused(ErrorCode::stale_cancel, "取消の期限を過ぎている"));
		const bool again = found->row.cancel_id.has_value();
		if (!again) {
			//先に残す。台帳へ伝えた後に落ちても、誰の取消かが分かる
			found->row.cancel_id = request.cancel_id;
			found->row.seq += 1;
			save(found->row);
		}
		if (found->row.request_id) (void)deps_.ledger->cancel(*found->row.request_id, "ana");
		const auto after = refresh(std::move(found->row));
		if (after.unknown) return std::unexpected(unknown(*after.unknown));
		return replied(CancelReply{again ? CancelDisposition::already_requested : CancelDisposition::requested, snapshot_of(after.row)});
	});
}

std::optional<JobRunView> JobRuns::view(const std::string& execution) {
	const std::lock_guard lock(mutex_);
	const auto row = find("execution = ?", {execution});
	return row ? std::optional(view_of(*row)) : std::nullopt;
}

std::optional<JobRunView> JobRuns::last_of(const std::string& tenant, const std::string& project, const std::string& run) {
	const std::lock_guard lock(mutex_);
	const auto row = find("tenant = ? AND project = ? AND wf_run = ? ORDER BY rowid DESC LIMIT 1", {tenant, project, run});
	return row ? std::optional(view_of(*row)) : std::nullopt;
}

JobRunView JobRuns::view_of(const Row& row) {
	const auto found = refresh(row);
	const auto run = found.row.request_id ? deps_.ledger->find(*found.row.request_id) : std::nullopt;
	return JobRunView{found.row.request_id, found.row.note, run ? place_in(*run).text : std::string(), run ? run->value("answer", Json()) : Json(), found.unknown.has_value()};
}

} // namespace concordia::ana
