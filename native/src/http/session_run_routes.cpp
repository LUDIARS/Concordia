// Domain: http-interface
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版)
#include "http/session_run_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"
#include "shared/iso_time.hpp"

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
constexpr std::string_view kBearer = "Bearer ";

//鍵と資格を含む答えがあるので、どれも残させない
ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

Json reason_json(const std::optional<runs::Refusal>& refusal) { return refusal ? Json(std::string(runs::name_of(*refusal))) : Json(nullptr); }
Json time_json(std::int64_t at) { return Json(shared::format_iso_ms(at)); }

std::optional<std::string> bearer(const ServerRequest& request) {
	const auto header = request.header("authorization");
	if (!header) return std::nullopt;
	const auto value = lapilli::text::js_trim(*header);
	if (value.size() <= kBearer.size() || !value.starts_with(kBearer)) return std::nullopt;
	return value.substr(kBearer.size());
}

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

ServerResponse claim(runs::Ledger& ledger, const ServerRequest& request) {
	const auto credential = request.header(kExchangeCredentialHeader);
	if (!credential || credential->empty()) return error_response(401, "unauthorized");
	const auto parsed = runs::parse_claim(request.body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto answer = ledger.claim(std::string(*credential), *parsed.value);
	if (!answer.authorized) return error_response(401, "unauthorized");
	if (answer.refusal) return private_json(200, Json{{"ok", true}, {"granted", false}, {"reason", reason_json(answer.refusal)}});
	return private_json(200, Json{{"ok", true}, {"granted", true}, {"reason", nullptr}, {"key", answer.key}, {"work", answer.work}, {"leaseExpiresAt", time_json(answer.lease_expires_at)},
		{"expiresAt", time_json(answer.expires_at)}});
}

ServerResponse report(runs::Ledger& ledger, const ServerRequest& request) {
	const auto key = bearer(request);
	if (!key) return error_response(401, "unauthorized");
	const auto parsed = runs::parse_report(request.body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto answer = ledger.report(*key, *parsed.value);
	if (!answer.authorized) return error_response(401, "unauthorized");
	return private_json(200, Json{{"ok", true}, {"accepted", !answer.refusal}, {"reason", reason_json(answer.refusal)},
		{"leaseExpiresAt", answer.refusal ? Json(nullptr) : time_json(answer.lease_expires_at)}, {"cancel", answer.cancel || answer.refusal.has_value()}});
}

ServerResponse finish(runs::Ledger& ledger, const ServerRequest& request) {
	const auto key = bearer(request);
	if (!key) return error_response(401, "unauthorized");
	const auto parsed = runs::parse_finish(request.body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto answer = ledger.finish(*key, *parsed.value);
	if (!answer.authorized) return error_response(401, "unauthorized");
	const char* status = answer.refusal ? "rejected" : answer.duplicate ? "duplicate" : "accepted";
	return private_json(200, Json{{"ok", true}, {"status", status}, {"reason", reason_json(answer.refusal)}, {"state", std::string(runs::name_of(answer.state))}});
}

ServerResponse attempts(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	//交換用の資格を提供元の出口で付ける形を本物で確かめるまで、外からは受けない
	if (context.public_side) return error_response(403, "not_public");
	if (!federation::is_allowed_federation_remote(request.remote_address)) return error_response(403, "remote_not_allowed");
	const bool known = parts.size() == 2 && (parts[1] == "claim" || parts[1] == "report" || parts[1] == "finish");
	if (!known) return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	if (parts[1] == "claim") return claim(*deps.ledger, request);
	return parts[1] == "report" ? report(*deps.ledger, request) : finish(*deps.ledger, request);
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
	return private_json(200, Json{{"ok", true}, {"ledgerEpoch", status.epoch}, {"halted", status.halted}, {"haltReason", status.halted ? Json(status.halt_reason) : Json(nullptr)}});
}

// ---- 起動役 ----

ServerResponse launcher(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	const auto& site_id = *caller.site_id;
	if (rest.empty()) {
		if (!is_read(request)) return error_response(405, "method_not_allowed");
		return private_json(200, Json{{"ok", true}, {"reserved", deps.ledger->reserved(site_id)}});
	}
	if (rest != "launch" && rest != "receipt") return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	if (rest == "launch") {
		const auto parsed = runs::parse_launch(request.body);
		if (!parsed.value) return invalid_report(parsed.error);
		const auto answer = deps.ledger->launch(site_id, *parsed.value);
		return private_json(200, Json{{"ok", true}, {"granted", !answer.refusal}, {"reason", reason_json(answer.refusal)}, {"claimBy", answer.refusal ? Json(nullptr) : time_json(answer.claim_by)}});
	}
	const auto parsed = runs::parse_receipt(request.body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto refusal = deps.ledger->receipt(site_id, *parsed.value);
	return private_json(200, Json{{"ok", true}, {"recorded", !refusal}, {"reason", reason_json(refusal)}});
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

ServerResponse decide(runs::Ledger& ledger, const std::vector<std::string>& parts, const std::string& body, const std::string& by) {
	const auto is = [&](std::size_t size, std::string_view first, std::string_view last) { return parts.size() == size && parts.front() == first && parts.back() == last; };
	if (is(1, "targets", "targets")) return register_target(ledger, body, by);
	if (is(1, "workflows", "workflows")) return register_workflow(ledger, body, by);
	if (is(3, "targets", "state") || is(3, "workflows", "state")) return set_state(ledger, parts, body, by);
	if (is(3, "requests", "resolve")) return resolve(ledger, parts[1], body, by);
	if (is(2, "ledger", "restored")) return private_json(200, Json{{"ok", true}, {"ledgerEpoch", ledger.declare_restored(by).epoch}});
	if (is(2, "ledger", "resume")) return ledger.resume(by) ? private_json(200, Json{{"ok", true}}) : error_response(409, "unresolved_requests");
	return error_response(404, "not_found");
}

ServerResponse admin(const SessionRunRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	if (is_read(request)) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
		return rest.empty() ? private_json(200, deps.ledger->admin_view()) : error_response(404, "not_found");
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
