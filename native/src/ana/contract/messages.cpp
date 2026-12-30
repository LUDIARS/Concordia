// Domain: ana-engine
#include "ana/contract/messages.hpp"

#include "ana/contract/cbor.hpp"

#include <algorithm>
#include <array>
#include <concepts>

namespace concordia::ana {

namespace {

constexpr std::array<std::pair<Operation, std::string_view>, 6> kOperations{{{Operation::describe, "Describe"}, {Operation::execute, "Execute"},
	{Operation::get_status, "GetStatus"}, {Operation::get_result, "GetResult"}, {Operation::cancel, "Cancel"}, {Operation::report_event, "ReportEvent"}}};
constexpr std::array<std::pair<ErrorCode, std::string_view>, 20> kErrors{{{ErrorCode::transport_malformed, "TRANSPORT_MALFORMED"},
	{ErrorCode::transport_operation_unknown, "TRANSPORT_OPERATION_UNKNOWN"}, {ErrorCode::version_unsupported, "VERSION_UNSUPPORTED"},
	{ErrorCode::unauthenticated, "UNAUTHENTICATED"}, {ErrorCode::invalid_argument, "INVALID_ARGUMENT"}, {ErrorCode::forbidden, "FORBIDDEN"},
	{ErrorCode::approval_required, "APPROVAL_REQUIRED"}, {ErrorCode::origin_rejected, "ORIGIN_REJECTED"}, {ErrorCode::pin_mismatch, "PIN_MISMATCH"},
	{ErrorCode::expired, "EXPIRED"}, {ErrorCode::idem_conflict, "IDEM_CONFLICT"}, {ErrorCode::event_conflict, "EVENT_CONFLICT"},
	{ErrorCode::not_found, "NOT_FOUND"}, {ErrorCode::gone, "GONE"}, {ErrorCode::stale_cancel, "STALE_CANCEL"},
	{ErrorCode::cancel_unsupported, "CANCEL_UNSUPPORTED"}, {ErrorCode::precondition_failed, "PRECONDITION_FAILED"}, {ErrorCode::not_ready, "NOT_READY"},
	{ErrorCode::busy, "BUSY"}, {ErrorCode::unavailable, "UNAVAILABLE"}}};
constexpr std::array<std::pair<CancelDisposition, std::string_view>, 3> kCancel{{{CancelDisposition::requested, "requested"},
	{CancelDisposition::already_requested, "already-requested"}, {CancelDisposition::already_terminal, "already-terminal"}}};
constexpr std::array<std::pair<EventKind, std::string_view>, 4> kKinds{{{EventKind::accepted, "accepted"}, {EventKind::running, "running"},
	{EventKind::cancel_requested, "cancel-requested"}, {EventKind::terminal, "terminal"}}};
constexpr std::array<std::pair<Receipt, std::string_view>, 4> kReceipts{{{Receipt::stored, "stored"}, {Receipt::duplicate, "duplicate"},
	{Receipt::buffered, "buffered"}, {Receipt::stale, "stale"}}};

template <class T>
std::string_view name_in(const T& table, auto value) {
	const auto found = std::ranges::find(table, value, [](const auto& row) { return row.first; });
	return found == table.end() ? std::string_view("?") : found->second;
}
template <class T>
auto parse_in(const T& table, std::string_view text) -> std::optional<typename T::value_type::first_type> {
	const auto found = std::ranges::find(table, text, [](const auto& row) { return row.second; });
	if (found == table.end()) return std::nullopt;
	return found->first;
}

std::string str(std::string_view text) { return std::string(text); }

//部分の map を読んで target に入れる
template <class T, std::invocable<const Json&, const std::string&> F>
void part(ObjectReader& reader, std::string_view key, F read, T& target) {
	const Json* member = reader.member(key);
	if (member == nullptr) return;
	auto parsed = read(*member, reader.at(key));
	if (parsed) target = std::move(*parsed);
	else reader.adopt(parsed.error());
}

std::int64_t time_of(ObjectReader& reader, std::string_view key) { return parse_time(reader.time(key)).value_or(0); }

template <class T>
Checked<T> done(ObjectReader& reader, T value) {
	if (!reader.ok()) return std::unexpected(*reader.error());
	return value;
}

Checked<EntityState> parse_entity(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"of", "entity", "revision", "state"});
	EntityState out{r.name("of"), r.id("entity"), r.integer("revision", 1, kMaxSafeInteger), r.name("state")};
	return done(r, std::move(out));
}
Json to_json(const EntityState& value) {
	return Json{{"of", value.of}, {"entity", value.entity}, {"revision", value.revision}, {"state", value.state}};
}

//kick を由来に名乗る {by:"kick", kick}
std::string read_kick_origin(ObjectReader& reader, std::string_view key) {
	const Json* member = reader.member(key);
	if (member == nullptr) return {};
	ObjectReader o(*member, reader.at(key), {"by", "kick"});
	o.one_of("by", {"kick"});
	const auto kick = o.id("kick");
	if (!o.ok()) reader.adopt(*o.error());
	return kick;
}


} // namespace

std::string_view name_of(Operation value) { return name_in(kOperations, value); }
std::optional<Operation> parse_operation(std::string_view text) { return parse_in(kOperations, text); }
std::string_view name_of(ErrorCode value) { return name_in(kErrors, value); }
std::optional<ErrorCode> parse_error_code(std::string_view text) { return parse_in(kErrors, text); }
std::string_view name_of(CancelDisposition value) { return name_in(kCancel, value); }
std::string_view name_of(EventKind value) { return name_in(kKinds, value); }
std::string_view name_of(Receipt value) { return name_in(kReceipts, value); }
std::optional<Receipt> parse_receipt(std::string_view text) { return parse_in(kReceipts, text); }

Json to_json(const Context& v) {
	Json out{{"tenant", v.tenant}, {"project", v.project}, {"chain", v.chain}, {"call", v.call}};
	if (v.parent_call) out["parentCall"] = *v.parent_call;
	return out;
}
Json to_json(const Pin& v) {
	return Json{{"service", v.service}, {"subject", v.subject}, {"version", v.version.text()}, {"revision", v.revision}, {"declRev", v.decl_rev},
		{"contractVersion", v.contract_version}};
}
Json to_json(const Target& v) { return Json{{"pin", to_json(v.pin)}, {"kick", v.kick}, {"attempt", v.attempt}}; }
Json to_json(const Origin& v) {
	Json out{{"by", v.by}, {"root", v.root}, {"run", v.run}, {"step", v.step}, {"flow", v.flow}, {"flowRev", v.flow_rev}};
	if (v.parent) out["parent"] = *v.parent;
	return out;
}
Json to_json(const Snapshot& v) {
	Json out{{"execution", v.execution}, {"status", str(name_of(v.status))}, {"seq", v.seq}, {"observedAt", format_time(v.observed_at)},
		{"effect", str(name_of(v.effect))}, {"cancelPending", v.cancel_pending}};
	if (v.result_id) out["resultId"] = *v.result_id;
	return out;
}
Json to_json(const Result& v) {
	Json out{{"id", v.id}, {"origin", {{"by", "kick"}, {"kick", v.kick}}}, {"attempt", v.attempt}, {"status", str(name_of(v.status))},
		{"startedAt", format_time(v.started_at)}, {"finishedAt", format_time(v.finished_at)}, {"effect", str(name_of(v.effect))}};
	if (v.status == ExecStatus::succeeded) {
		out["outcome"] = v.outcome.value_or("");
		out["refs"] = v.refs;
		Json entities = Json::array();
		for (const auto& entity : v.entities) entities.push_back(to_json(entity));
		out["entities"] = std::move(entities);
	}
	if (v.error) {
		Json error{{"kind", v.error->kind}, {"retryable", v.error->retryable}};
		if (v.error->retry_after_ms) error["retryAfterMs"] = *v.error->retry_after_ms;
		out["error"] = std::move(error);
	}
	if (v.cancel_id) out["cancelId"] = *v.cancel_id;
	return out;
}
Json to_json(const DescribeRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"service", v.service}};
	if (v.wanted_rev) out["wantedRev"] = *v.wanted_rev;
	return out;
}
Json to_json(const DescribeReply& v) { return Json{{"catalog", v.catalog}, {"declRev", v.decl_rev}}; }
Json to_json(const ExecuteRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"target", to_json(v.target)}, {"origin", to_json(v.origin)}, {"idem", v.idem}, {"inputHash", v.input_hash},
		{"args", v.args}, {"acceptBy", format_time(v.accept_by)}, {"deadline", format_time(v.deadline)}, {"waitMs", v.wait_ms}};
	if (v.approval_id) out["approvalId"] = *v.approval_id;
	if (v.previous_kick) out["previousKick"] = *v.previous_kick;
	return out;
}
Json to_json(const ExecuteReply& v) {
	Json out{{"snapshot", to_json(v.snapshot)}};
	if (v.result) out["result"] = to_json(*v.result);
	return out;
}
Json to_json(const GetStatusRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"target", to_json(v.target)}};
	if (v.execution) out["execution"] = *v.execution;
	if (v.min_seq) out["minSeq"] = *v.min_seq;
	return out;
}
Json to_json(const GetResultRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"target", to_json(v.target)}};
	if (v.execution) out["execution"] = *v.execution;
	if (v.result_id) out["resultId"] = *v.result_id;
	return out;
}
Json to_json(const CancelRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"target", to_json(v.target)}, {"execution", v.execution}, {"cancelId", v.cancel_id},
		{"expectedSeq", v.expected_seq}, {"validUntil", format_time(v.valid_until)}, {"reason", v.reason}};
	if (v.approval_id) out["approvalId"] = *v.approval_id;
	return out;
}
Json to_json(const CancelReply& v) { return Json{{"disposition", str(name_of(v.disposition))}, {"snapshot", to_json(v.snapshot)}}; }
Json to_json(const ReportEventRequest& v) {
	Json out{{"ctx", to_json(v.ctx)}, {"target", to_json(v.target)}, {"origin", {{"by", "kick"}, {"kick", v.target.kick}}}, {"eventId", v.event_id},
		{"kind", str(name_of(v.kind))}, {"snapshot", to_json(v.snapshot)}};
	if (v.fact) {
		Json fact{{"subject", v.fact->subject}, {"fields", v.fact->fields}};
		if (v.fact->entity) fact["entity"] = to_json(*v.fact->entity);
		out["fact"] = std::move(fact);
	}
	if (v.result) out["result"] = to_json(*v.result);
	return out;
}
Json to_json(const ReportEventReply& v) {
	return Json{{"eventId", v.event_id}, {"receipt", str(name_of(v.receipt))}, {"throughSeq", v.through_seq}};
}

Checked<Context> parse_context(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"tenant", "project", "chain", "call", "parentCall"});
	Context out{r.id("tenant"), r.id("project"), r.id("chain"), r.id("call"), r.optional_id("parentCall")};
	return done(r, std::move(out));
}
Checked<Pin> parse_pin(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"service", "subject", "version", "revision", "declRev", "contractVersion"});
	Pin out{r.id("service"), r.subject("subject"), r.version("version"), r.integer("revision", 1, kMaxSafeInteger), r.hash("declRev"),
		r.integer("contractVersion", 1, 65535)};
	return done(r, std::move(out));
}
Checked<Target> parse_target(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"pin", "kick", "attempt"});
	Target out;
	part(r, "pin", parse_pin, out.pin);
	out.kick = r.id("kick");
	out.attempt = r.integer("attempt", 1, 8);
	return done(r, std::move(out));
}
Checked<Origin> parse_origin(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"by", "root", "parent", "run", "step", "flow", "flowRev"});
	Origin out;
	out.by = r.one_of("by", {"flow", "session"});
	out.root = r.id("root");
	out.parent = r.optional_id("parent");
	out.run = r.id("run");
	out.step = r.id("step");
	out.flow = r.name("flow");
	out.flow_rev = r.integer("flowRev", 1, kMaxSafeInteger);
	return done(r, std::move(out));
}
Checked<Snapshot> parse_snapshot(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"execution", "status", "seq", "observedAt", "effect", "cancelPending", "resultId"});
	Snapshot out;
	out.execution = r.id("execution");
	out.status = parse_exec_status(r.one_of("status", {"accepted", "running", "succeeded", "failed", "cancelled", "timed_out"})).value_or(ExecStatus::accepted);
	out.seq = r.integer("seq", 1, kMaxSafeInteger);
	out.observed_at = time_of(r, "observedAt");
	out.effect = parse_effect(r.one_of("effect", {"none", "committed", "partial", "unknown"})).value_or(Effect::unknown);
	out.cancel_pending = r.boolean("cancelPending");
	out.result_id = r.optional_id("resultId");
	if (r.ok()) {
		if (is_terminal(out.status) != out.result_id.has_value()) r.fail("resultId", "終端のときだけ必須");
		if (is_terminal(out.status) && out.cancel_pending) r.fail("cancelPending", "終端では false");
	}
	return done(r, std::move(out));
}
Checked<Result> parse_result(const Json& value, const std::string& path) {
	ObjectReader r(value, path, {"id", "origin", "attempt", "status", "startedAt", "finishedAt", "effect", "outcome", "refs", "entities", "error", "cancelId"});
	Result out;
	out.id = r.id("id");
	out.kick = read_kick_origin(r, "origin");
	out.attempt = r.integer("attempt", 1, 8);
	out.status = parse_exec_status(r.one_of("status", {"succeeded", "failed", "cancelled", "timed_out"})).value_or(ExecStatus::failed);
	out.started_at = time_of(r, "startedAt");
	out.finished_at = time_of(r, "finishedAt");
	out.effect = parse_effect(r.one_of("effect", {"none", "committed", "partial", "unknown"})).value_or(Effect::unknown);
	const bool succeeded = out.status == ExecStatus::succeeded;
	for (const char* key : {"outcome", "refs", "entities"}) {
		if (r.has(key) != succeeded) r.fail(key, "成功のときだけ必須");
	}
	if (r.has("error") != (out.status == ExecStatus::failed)) r.fail("error", "失敗のときだけ必須");
	if (r.has("cancelId") != (out.status == ExecStatus::cancelled)) r.fail("cancelId", "取消のときだけ必須");
	if (r.ok() && succeeded) {
		out.outcome = r.name("outcome");
		if (const Json* refs = r.member("refs")) {
			if (refs->is_object()) out.refs = *refs;
			else r.fail("refs", "map が要る");
		}
		if (const Json* entities = r.array("entities", 0, 64)) {
			std::size_t index = 0;
			for (const auto& item : *entities) {
				auto entity = parse_entity(item, index_path(r.at("entities"), index++));
				if (!entity) {
					r.adopt(entity.error());
					break;
				}
				out.entities.push_back(std::move(*entity));
			}
		}
	}
	if (r.ok() && r.has("error")) {
		ObjectReader e(*r.member("error"), r.at("error"), {"kind", "retryable", "retryAfterMs"});
		out.error = Problem{e.name("kind"), e.boolean("retryable"), e.optional_integer("retryAfterMs", 1, kMaxDurationMs)};
		if (!e.ok()) r.adopt(*e.error());
	}
	if (r.ok() && r.has("cancelId")) out.cancel_id = r.id("cancelId");
	if (r.ok() && out.finished_at < out.started_at) r.fail("finishedAt", "startedAt より前");
	return done(r, std::move(out));
}
Checked<DescribeRequest> parse_describe_request(const Json& value) {
	ObjectReader r(value, "describe", {"ctx", "service", "wantedRev"});
	DescribeRequest out;
	part(r, "ctx", parse_context, out.ctx);
	out.service = r.id("service");
	if (r.has("wantedRev")) out.wanted_rev = r.hash("wantedRev");
	return done(r, std::move(out));
}
Checked<DescribeReply> parse_describe_reply(const Json& value) {
	ObjectReader r(value, "describe.data", {"catalog", "declRev"});
	DescribeReply out;
	if (const Json* catalog = r.member("catalog")) out.catalog = *catalog;
	out.decl_rev = r.hash("declRev");
	return done(r, std::move(out));
}
Checked<ExecuteRequest> parse_execute_request(const Json& value) {
	ObjectReader r(value, "execute", {"ctx", "target", "origin", "idem", "inputHash", "args", "acceptBy", "deadline", "waitMs", "approvalId", "previousKick"});
	ExecuteRequest out;
	part(r, "ctx", parse_context, out.ctx);
	part(r, "target", parse_target, out.target);
	part(r, "origin", parse_origin, out.origin);
	out.idem = r.id("idem");
	out.input_hash = r.hash("inputHash");
	if (const Json* args = r.member("args")) {
		if (args->is_object()) out.args = *args;
		else r.fail("args", "map が要る");
	}
	out.accept_by = time_of(r, "acceptBy");
	out.deadline = time_of(r, "deadline");
	out.wait_ms = r.integer("waitMs", 1, kMaxDurationMs);
	out.approval_id = r.optional_id("approvalId");
	out.previous_kick = r.optional_id("previousKick");
	if (r.ok() && out.accept_by > out.deadline) r.fail("acceptBy", "deadline 以下");
	if (r.ok() && out.target.attempt > 1 && !out.previous_kick) r.fail("previousKick", "再試行では必須");
	if (r.ok() && out.previous_kick == out.target.kick) r.fail("previousKick", "自分自身は指せない");
	return done(r, std::move(out));
}
Checked<ExecuteReply> parse_execute_reply(const Json& value) {
	ObjectReader r(value, "execute.data", {"snapshot", "result"});
	ExecuteReply out;
	part(r, "snapshot", parse_snapshot, out.snapshot);
	if (r.has("result")) {
		Result result;
		part(r, "result", parse_result, result);
		out.result = std::move(result);
	}
	if (r.ok() && is_terminal(out.snapshot.status) != out.result.has_value()) r.fail("result", "終端のときだけ必須");
	return done(r, std::move(out));
}
Checked<GetStatusRequest> parse_get_status_request(const Json& value) {
	ObjectReader r(value, "get-status", {"ctx", "target", "execution", "minSeq"});
	GetStatusRequest out;
	part(r, "ctx", parse_context, out.ctx);
	part(r, "target", parse_target, out.target);
	out.execution = r.optional_id("execution");
	out.min_seq = r.optional_integer("minSeq", 0, kMaxSafeInteger);
	return done(r, std::move(out));
}
Checked<Snapshot> parse_get_status_reply(const Json& value) {
	ObjectReader r(value, "get-status.data", {"snapshot"});
	Snapshot out;
	part(r, "snapshot", parse_snapshot, out);
	return done(r, std::move(out));
}
Checked<GetResultRequest> parse_get_result_request(const Json& value) {
	ObjectReader r(value, "get-result", {"ctx", "target", "execution", "resultId"});
	GetResultRequest out;
	part(r, "ctx", parse_context, out.ctx);
	part(r, "target", parse_target, out.target);
	out.execution = r.optional_id("execution");
	out.result_id = r.optional_id("resultId");
	return done(r, std::move(out));
}
Checked<ExecuteReply> parse_get_result_reply(const Json& value) {
	auto out = parse_execute_reply(value);
	if (out && !out->result) return std::unexpected(ContractError{"get-result.data.result", "必須"});
	return out;
}
Checked<CancelRequest> parse_cancel_request(const Json& value) {
	ObjectReader r(value, "cancel", {"ctx", "target", "execution", "cancelId", "expectedSeq", "validUntil", "reason", "approvalId"});
	CancelRequest out;
	part(r, "ctx", parse_context, out.ctx);
	part(r, "target", parse_target, out.target);
	out.execution = r.id("execution");
	out.cancel_id = r.id("cancelId");
	out.expected_seq = r.integer("expectedSeq", 1, kMaxSafeInteger);
	out.valid_until = time_of(r, "validUntil");
	out.reason = r.name("reason");
	out.approval_id = r.optional_id("approvalId");
	return done(r, std::move(out));
}
Checked<CancelReply> parse_cancel_reply(const Json& value) {
	ObjectReader r(value, "cancel.data", {"disposition", "snapshot"});
	CancelReply out;
	out.disposition = parse_in(kCancel, r.one_of("disposition", {"requested", "already-requested", "already-terminal"})).value_or(CancelDisposition::requested);
	part(r, "snapshot", parse_snapshot, out.snapshot);
	if (r.ok() && (out.disposition == CancelDisposition::already_terminal) != is_terminal(out.snapshot.status)) {
		//要求の処理中に停止まで確かめられた requested は、終端の snapshot を返してよい
		if (out.disposition == CancelDisposition::already_terminal) r.fail("disposition", "already-terminal なのに終端でない");
	}
	return done(r, std::move(out));
}
Checked<ReportEventRequest> parse_report_event_request(const Json& value) {
	ObjectReader r(value, "report-event", {"ctx", "target", "origin", "eventId", "kind", "snapshot", "fact", "result"});
	ReportEventRequest out;
	part(r, "ctx", parse_context, out.ctx);
	part(r, "target", parse_target, out.target);
	const auto kick = read_kick_origin(r, "origin");
	if (r.ok() && kick != out.target.kick) r.fail("origin", "target の kick と違う");
	out.event_id = r.id("eventId");
	out.kind = parse_in(kKinds, r.one_of("kind", {"accepted", "running", "cancel-requested", "terminal"})).value_or(EventKind::running);
	part(r, "snapshot", parse_snapshot, out.snapshot);
	if (const Json* fact = r.optional_member("fact")) {
		ObjectReader f(*fact, r.at("fact"), {"subject", "fields", "entity"});
		Fact read;
		read.subject = f.subject("subject");
		if (const Json* fields = f.member("fields")) read.fields = *fields;
		if (const Json* entity = f.optional_member("entity")) {
			auto parsed = parse_entity(*entity, f.at("entity"));
			if (parsed) read.entity = std::move(*parsed);
			else f.adopt(parsed.error());
		}
		if (!f.ok()) r.adopt(*f.error());
		out.fact = std::move(read);
	}
	if (r.has("result")) {
		Result result;
		part(r, "result", parse_result, result);
		out.result = std::move(result);
	}
	if (r.ok()) {
		const auto status = out.snapshot.status;
		const bool fits = out.kind == EventKind::accepted ? status == ExecStatus::accepted && !out.snapshot.cancel_pending
			: out.kind == EventKind::running              ? status == ExecStatus::running && !out.snapshot.cancel_pending
			: out.kind == EventKind::cancel_requested     ? !is_terminal(status) && out.snapshot.cancel_pending
														  : is_terminal(status);
		if (!fits) r.fail("kind", "snapshot の状態と合わない");
		if ((out.kind == EventKind::terminal) != out.result.has_value()) r.fail("result", "terminal のときだけ必須");
	}
	return done(r, std::move(out));
}
Checked<ReportEventReply> parse_report_event_reply(const Json& value) {
	ObjectReader r(value, "report-event.data", {"eventId", "receipt", "throughSeq"});
	ReportEventReply out;
	out.event_id = r.id("eventId");
	out.receipt = parse_receipt(r.one_of("receipt", {"stored", "duplicate", "buffered", "stale"})).value_or(Receipt::stored);
	out.through_seq = r.integer("throughSeq", 0, kMaxSafeInteger);
	return done(r, std::move(out));
}

std::optional<ContractError> check_result(const Result& result, const Snapshot& snapshot, const Target& target, const Action& action) {
	const auto bad = [](const char* path, std::string message) { return ContractError{std::string("result.") + path, std::move(message)}; };
	if (result.kick != target.kick) return bad("origin.kick", "頼んだ kick と違う");
	if (result.attempt != target.attempt) return bad("attempt", "頼んだ試行と違う");
	if (snapshot.result_id != result.id) return bad("id", "snapshot の resultId と違う");
	if (snapshot.status != result.status) return bad("status", "snapshot と違う");
	if (snapshot.effect != result.effect) return bad("effect", "snapshot と違う");
	if (!action.exec.write && result.effect != Effect::none) return bad("effect", "読取なのに効果がある");
	if (result.status == ExecStatus::failed) {
		//業務の理由は宣言から、共通の理由は再試行できないものだけ
		const Failure* failure = action.failure(result.error->kind);
		const bool common = result.error->kind == "authority-lost" || result.error->kind == "interrupted" || result.error->kind == "effect-uncertain";
		if (failure == nullptr && !common) return bad("error.kind", "宣言に無い理由: " + result.error->kind);
		if (result.error->retryable && (failure == nullptr || !failure->retryable || result.effect != Effect::none)) return bad("error.retryable", "宣言と合わない");
		return std::nullopt;
	}
	if (result.status != ExecStatus::succeeded) return std::nullopt;
	const Outcome* outcome = action.outcome(*result.outcome);
	if (outcome == nullptr) return bad("outcome", "宣言に無い結論: " + *result.outcome);
	if (auto error = check_values(outcome->gives, result.refs, "result.refs")) return error;
	for (const auto& touch : outcome->touches) {
		if (std::ranges::none_of(result.entities, [&touch](const EntityState& e) { return e.of == touch.of && e.state == touch.state; })) {
			return bad("entities", "宣言した対象の状態が無い: " + touch.of + "/" + touch.state);
		}
	}
	for (const auto& entity : result.entities) {
		if (std::ranges::none_of(outcome->touches, [&entity](const Touch& t) { return t.of == entity.of && t.state == entity.state; })) {
			return bad("entities", "宣言に無い対象の状態: " + entity.of + "/" + entity.state);
		}
	}
	return std::nullopt;
}

Checked<std::string> input_hash(const InputIdentity& input) {
	return cbor::digest(Json{{"tenant", input.tenant}, {"project", input.project}, {"requester", input.requester}, {"subject", input.subject_ref},
		{"run", input.run}, {"step", input.step}, {"pin", to_json(input.pin)}, {"args", input.args}});
}

} // namespace concordia::ana
