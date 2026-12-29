// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版) / 8. 起動役とランナーの口
#include "session_runs/answers.hpp"

#include "shared/iso_time.hpp"

namespace concordia::session_runs {

namespace {

Json reason_json(const std::optional<Refusal>& refusal) { return refusal ? Json(std::string(name_of(*refusal))) : Json(nullptr); }
Json time_json(std::int64_t at) { return Json(shared::format_iso_ms(at)); }
CallAnswer invalid(const std::string& detail) { return {400, Json{{"error", "invalid_body"}, {"detail", detail}}}; }

CallAnswer launch(Ledger& ledger, const std::string& site_id, const std::string& body) {
	const auto parsed = parse_launch(body);
	if (!parsed.value) return invalid(parsed.error);
	const auto answer = ledger.launch(site_id, *parsed.value);
	return {200, Json{{"ok", true}, {"granted", !answer.refusal}, {"reason", reason_json(answer.refusal)}, {"claimBy", answer.refusal ? Json(nullptr) : time_json(answer.claim_by)}}};
}

CallAnswer receipt(Ledger& ledger, const std::string& site_id, const std::string& body) {
	const auto parsed = parse_receipt(body);
	if (!parsed.value) return invalid(parsed.error);
	const auto refusal = ledger.receipt(site_id, *parsed.value);
	return {200, Json{{"ok", true}, {"recorded", !refusal}, {"reason", reason_json(refusal)}}};
}

CallAnswer claim(Ledger& ledger, const std::string& credential, const std::string& body) {
	const auto parsed = parse_claim(body);
	if (!parsed.value) return invalid(parsed.error);
	const auto answer = ledger.claim(credential, *parsed.value);
	if (!answer.authorized) return error_answer(401, "unauthorized");
	if (answer.refusal) return {200, Json{{"ok", true}, {"granted", false}, {"reason", reason_json(answer.refusal)}}};
	return {200, Json{{"ok", true}, {"granted", true}, {"reason", nullptr}, {"key", answer.key}, {"work", answer.work}, {"leaseExpiresAt", time_json(answer.lease_expires_at)},
					 {"expiresAt", time_json(answer.expires_at)}}};
}

CallAnswer report(Ledger& ledger, const std::string& key, const std::string& body) {
	const auto parsed = parse_report(body);
	if (!parsed.value) return invalid(parsed.error);
	const auto answer = ledger.report(key, *parsed.value);
	if (!answer.authorized) return error_answer(401, "unauthorized");
	return {200, Json{{"ok", true}, {"accepted", !answer.refusal}, {"reason", reason_json(answer.refusal)},
					 {"leaseExpiresAt", answer.refusal ? Json(nullptr) : time_json(answer.lease_expires_at)}, {"cancel", answer.cancel || answer.refusal.has_value()}}};
}

CallAnswer finish(Ledger& ledger, const std::string& key, const std::string& body) {
	const auto parsed = parse_finish(body);
	if (!parsed.value) return invalid(parsed.error);
	const auto answer = ledger.finish(key, *parsed.value);
	if (!answer.authorized) return error_answer(401, "unauthorized");
	const char* status = answer.refusal ? "rejected" : answer.duplicate ? "duplicate" : "accepted";
	return {200, Json{{"ok", true}, {"status", status}, {"reason", reason_json(answer.refusal)}, {"state", std::string(name_of(answer.state))}}};
}

} // namespace

std::string_view name_of(LauncherCall value) {
	switch (value) {
	case LauncherCall::Reserved: return "reserved";
	case LauncherCall::Launch: return "launch";
	case LauncherCall::Receipt: return "receipt";
	}
	return "reserved";
}
std::string_view name_of(AttemptCall value) {
	switch (value) {
	case AttemptCall::Claim: return "claim";
	case AttemptCall::Report: return "report";
	case AttemptCall::Finish: return "finish";
	}
	return "claim";
}
std::optional<LauncherCall> parse_launcher_call(std::string_view text) {
	for (const auto each : {LauncherCall::Reserved, LauncherCall::Launch, LauncherCall::Receipt}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}
std::optional<AttemptCall> parse_attempt_call(std::string_view text) {
	for (const auto each : {AttemptCall::Claim, AttemptCall::Report, AttemptCall::Finish}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}

CallAnswer error_answer(int status, std::string_view error) { return {status, Json{{"error", std::string(error)}}}; }

CallAnswer answer_launcher(Ledger& ledger, LauncherCall call, const std::string& site_id, const std::string& body) {
	switch (call) {
	case LauncherCall::Reserved: return {200, Json{{"ok", true}, {"reserved", ledger.reserved(site_id)}}};
	case LauncherCall::Launch: return launch(ledger, site_id, body);
	case LauncherCall::Receipt: return receipt(ledger, site_id, body);
	}
	return error_answer(404, "not_found");
}

CallAnswer answer_attempt(Ledger& ledger, AttemptCall call, const std::string& proof, const std::string& body) {
	if (proof.empty()) return error_answer(401, "unauthorized");
	switch (call) {
	case AttemptCall::Claim: return claim(ledger, proof, body);
	case AttemptCall::Report: return report(ledger, proof, body);
	case AttemptCall::Finish: return finish(ledger, proof, body);
	}
	return error_answer(404, "not_found");
}

} // namespace concordia::session_runs
