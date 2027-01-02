// Domain: http-interface
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)
#include "http/session_run_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "session_runs/answers.hpp"

#include <lapilli/text.hpp>

#include <utility>
#include <vector>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace runs = concordia::session_runs;

namespace {

constexpr std::string_view kRoot = "/v1/session-runs";
constexpr std::string_view kNexusRoot = "/v1/nexus/session-runs";
constexpr std::string_view kAdminRoot = "/v1/admin/session-runs";

//鍵と資格を含む答えがあるので、どれも残させない
ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse answered(const runs::CallAnswer& answer) { return private_json(answer.status, answer.body); }

// ---- 依頼元 ----

//登録の範囲と回数で守るが、出せるのはこの機械の中のサービスと、管理トークンを持つ人だけ
std::optional<ServerResponse> caller_rejection(const ServerRequest& request, const RequestContext& context) {
	if (!context.client && !context.assistant && !context.public_side && is_local_service(request)) return std::nullopt;
	return human_proof(context).rejection;
}

ServerResponse submit(runs::Ledger& ledger, const std::string& body) {
	const auto parsed = runs::parse_submission(body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto answer = ledger.submit(*parsed.value);
	using Kind = runs::SubmitAnswer::Kind;
	switch (answer.kind) {
	case Kind::Recorded:
	case Kind::Duplicate: return private_json(200, Json{{"ok", true}, {"duplicate", answer.kind == Kind::Duplicate}, {"run", answer.run}});
	case Kind::Conflict: return error_response(409, "conflict");
	case Kind::StaleEpoch: return error_response(409, "stale_epoch");
	case Kind::Halted: break;
	}
	return error_response(409, "ledger_halted");
}

ServerResponse requests(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const bool cancels = parts.size() == 3 && parts[2] == "cancel";
	if (parts.size() != 2 && !cancels) return error_response(404, "not_found");
	if (cancels != (request.method == "POST") || (!cancels && !is_read(request))) return error_response(405, "method_not_allowed");
	if (!cancels) {
		const auto run = deps.ledger->find(parts[1]);
		return run ? private_json(200, Json{{"ok", true}, {"run", *run}}) : error_response(404, "request_not_found");
	}
	using Cancel = runs::Ledger::Cancel;
	switch (deps.ledger->cancel(parts[1], context.viewer.user_id.value_or("local"))) {
	case Cancel::Cancelled: return private_json(200, Json{{"ok", true}, {"cancelled", true}});
	case Cancel::Requested: return private_json(200, Json{{"ok", true}, {"cancelled", false}});	//動いている物には、次の報告で伝える
	case Cancel::AlreadyOver: return error_response(409, "already_over");
	case Cancel::NotFound: break;
	}
	return error_response(404, "request_not_found");
}

// ---- ランナー ----

ServerResponse attempts(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	//交換用の資格を提供元の出口で付ける形を本物で確かめるまで、外からは受けない
	if (context.public_side) return error_response(403, "not_public");
	if (!federation::is_allowed_federation_remote(request.remote_address)) return error_response(403, "remote_not_allowed");
	const auto call = parts.size() == 2 ? runs::parse_attempt_call(parts[1]) : std::nullopt;
	if (!call) return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	const auto proof = *call == runs::AttemptCall::Claim ? request.header(kExchangeCredentialHeader) : bearer_key(request);
	return answered(runs::answer_attempt(*deps.ledger, *call, proof.value_or(""), request.body));
}

ServerResponse callers(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	const auto parts = path_segments(rest);
	if (!parts.empty() && parts[0] == "attempts") return attempts(deps, request, context, parts);
	if (auto rejected = caller_rejection(request, context)) return std::move(*rejected);
	if (parts.empty()) return request.method == "POST" ? submit(*deps.ledger, request.body) : error_response(405, "method_not_allowed");
	if (parts[0] == "requests") return requests(deps, request, context, parts);
	if (rest != "ledger") return error_response(404, "not_found");
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	const auto status = deps.ledger->status();
	return private_json(200, Json{{"ok", true}, {"ledgerEpoch", status.epoch}, {"halted", status.halted}, {"haltReason", status.halted ? Json(status.halt_reason) : Json(nullptr)},
		{"ready", status.ready}, {"readinessReasons", status.readiness_reasons}});
}

// ---- 起動役 ----

ServerResponse launcher(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	const auto call = rest.empty() ? std::optional(runs::LauncherCall::Reserved) : runs::parse_launcher_call(rest);
	if (!call || rest == runs::name_of(runs::LauncherCall::Reserved)) return error_response(404, "not_found");
	if (rest.empty() ? !is_read(request) : request.method != "POST") return error_response(405, "method_not_allowed");
	return answered(runs::answer_launcher(*deps.ledger, *call, *caller.site_id, request.body));
}

// ---- 人 ----

//{"<key>": true|false} だけの本文
std::optional<bool> single_flag(const std::string& text, const char* key) {
	const auto body = lapilli::json::try_parse(text);
	if (!body || !body->is_object() || body->size() != 1 || !body->contains(key) || !body->at(key).is_boolean()) return std::nullopt;
	return body->at(key).get<bool>();
}

ServerResponse register_target(runs::Ledger& ledger, const std::string& body, const std::string& by) {
	const auto parsed = runs::parse_target(body);
	if (!parsed.value) return invalid_report(parsed.error);
	return private_json(200, Json{{"ok", true}, {"id", parsed.value->id}, {"exchangeCredential", ledger.register_target(*parsed.value, by)}});
}

ServerResponse register_workflow(runs::Ledger& ledger, const std::string& body, const std::string& by) {
	const auto parsed = runs::parse_workflow(body);
	if (!parsed.value) return invalid_report(parsed.error);
	//空白や改行の違いは、同じ版の別の中身とは数えない
	const auto definition = lapilli::json::stringify(lapilli::json::parse(body));
	if (!ledger.register_workflow(definition, *parsed.value, by)) return error_response(409, "version_exists");
	return private_json(200, Json{{"ok", true}, {"id", parsed.value->id}, {"version", parsed.value->version}});
}

ServerResponse set_state(runs::Ledger& ledger, const std::vector<std::string>& parts, const std::string& body, const std::string& by) {
	const bool target = parts[0] == "targets";
	const auto flag = single_flag(body, target ? "verified" : "enabled");
	if (!flag) return error_response(400, "invalid_body");
	const bool found = target ? ledger.set_target_verified(parts[1], *flag, by) : ledger.set_workflow_enabled(parts[1], *flag, by);
	return found ? private_json(200, Json{{"ok", true}}) : error_response(404, target ? "target_not_found" : "workflow_not_found");
}

ServerResponse resolve(runs::Ledger& ledger, const std::string& request_id, const std::string& text, const std::string& by) {
	const auto body = lapilli::json::try_parse(text);
	const bool shaped = body && body->is_object() && body->size() == 1 && body->contains("conclusion") && body->at("conclusion").is_string();
	const auto conclusion = shaped ? runs::parse_conclusion(body->at("conclusion").get<std::string>()) : std::nullopt;
	if (!conclusion) return error_response(400, "invalid_body");
	using Resolve = runs::Ledger::Resolve;
	switch (ledger.resolve(request_id, *conclusion, by)) {
	case Resolve::Resolved: return private_json(200, Json{{"ok", true}});
	case Resolve::NotUnknown: return error_response(409, "not_unknown");
	case Resolve::NotFound: break;
	}
	return error_response(404, "request_not_found");
}

//検収は人の記録。run-check の判定を見た人が合格・不合格と短い理由を書く。実行の成否は変えない
ServerResponse acceptance(runs::Ledger& ledger, const std::string& request_id, const std::string& text, const std::string& by) {
	const auto body = lapilli::json::try_parse(text);
	const bool shaped = body && body->is_object() && body->contains("verdict") && body->at("verdict").is_string() &&
		(body->size() == 1 || (body->size() == 2 && body->contains("note") && body->at("note").is_string() && body->at("note").get<std::string>().size() <= 500));
	const auto verdict = shaped ? runs::parse_acceptance(body->at("verdict").get<std::string>()) : std::nullopt;
	if (!verdict) return error_response(400, "invalid_body");
	const auto note = body->contains("note") ? body->at("note").get<std::string>() : std::string();
	using Accept = runs::Ledger::Accept;
	switch (ledger.record_acceptance(request_id, *verdict, note, by)) {
	case Accept::Recorded: return private_json(200, Json{{"ok", true}, {"acceptance", runs::name_of(*verdict)}});
	case Accept::NotFinished: return error_response(409, "not_finished");
	case Accept::NotFound: break;
	}
	return error_response(404, "request_not_found");
}

ServerResponse decide(runs::Ledger& ledger, const std::vector<std::string>& parts, const std::string& body, const std::string& by) {
	const auto is = [&](std::size_t size, std::string_view first, std::string_view last) { return parts.size() == size && parts.front() == first && parts.back() == last; };
	if (is(1, "targets", "targets")) return register_target(ledger, body, by);
	if (is(1, "workflows", "workflows")) return register_workflow(ledger, body, by);
	if (is(3, "targets", "state") || is(3, "workflows", "state")) return set_state(ledger, parts, body, by);
	if (is(3, "requests", "resolve")) return resolve(ledger, parts[1], body, by);
	if (is(3, "requests", "acceptance")) return acceptance(ledger, parts[1], body, by);
	if (is(2, "ledger", "restored")) return private_json(200, Json{{"ok", true}, {"ledgerEpoch", ledger.declare_restored(by).epoch}});
	if (is(2, "ledger", "resume")) return ledger.resume(by) ? private_json(200, Json{{"ok", true}}) : error_response(409, "unresolved_requests");
	return error_response(404, "not_found");
}

//答えの文は、だれかの AI が書いた物。画面の会話の AI と、鍵を持つ道具には読ませない (書かれた指示に従わせない)
ServerResponse answer_text(runs::Ledger& ledger, const RequestContext& context, const std::string& request_id) {
	if (context.client || context.assistant) return error_response(403, "human_only");
	const auto run = ledger.find(request_id);
	if (!run) return error_response(404, "request_not_found");
	const auto kept = ledger.answer_of(request_id);
	if (!kept) return error_response(404, "answer_not_kept");
	return private_json(200, Json{{"ok", true}, {"requestId", request_id}, {"answer", *kept}, {"evidence", run->at("evidence")}});
}

ServerResponse admin(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	if (is_read(request)) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
		const auto parts = path_segments(rest);
		if (parts.size() == 3 && parts.front() == "requests" && parts.back() == "answer") return answer_text(*deps.ledger, context, parts[1]);
		if (!rest.empty()) return error_response(404, "not_found");
		auto view = deps.ledger->admin_view();
		view["workers"] = deps.workers ? deps.workers() : Json::array();
		return private_json(200, view);
	}
	if (request.method != "POST" || rest.empty()) return error_response(405, "method_not_allowed");
	auto proof = human_proof(context);
	if (proof.rejection) return std::move(*proof.rejection);
	return decide(*deps.ledger, path_segments(rest), request.body, proof.principal);
}

ServerResponse answer(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (const auto rest = path_below(request.path, kNexusRoot)) return launcher(deps, request, context, *rest);
	if (const auto rest = path_below(request.path, kAdminRoot)) return admin(deps, request, context, *rest);
	return callers(deps, request, context, *path_below(request.path, kRoot));
}

} // namespace

std::optional<std::string> bearer_key(const ServerRequest& request) {
	constexpr std::string_view kBearer = "Bearer ";
	const auto header = request.header("authorization");
	if (!header) return std::nullopt;
	const auto value = lapilli::text::js_trim(*header);
	if (value.size() <= kBearer.size() || !value.starts_with(kBearer)) return std::nullopt;
	return value.substr(kBearer.size());
}

std::optional<ServerResponse> handle_session_runs(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!path_below(request.path, kNexusRoot) && !path_below(request.path, kAdminRoot) && !path_below(request.path, kRoot)) return std::nullopt;
	if (!deps.ledger) return error_response(503, "session_runs_disabled");
	try {
		return answer(deps, request, context);
	} catch (const std::exception& error) {
		//DB か世代の控えを使えない。何も許していない
		if (deps.log) deps.log(std::string("session runs: ") + error.what());
		return error_response(503, "ledger_unavailable");
	}
}

} // namespace concordia::http
