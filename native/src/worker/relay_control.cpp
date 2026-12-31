// Domain: execution-worker
#include "worker/relay_control.hpp"

#include "chain/delegation_contract.hpp"
#include "chain/json_bridge.hpp"

#include <utility>

namespace concordia::worker {

using namespace chain;
using lapilli::Json;

namespace {

constexpr SinglePeer kControlPeer{.service = kSelfService, .contract_version = kRunRelayVersion, .unauthenticated = std::to_underlying(DelegationError::unauthenticated)};

ControlAnswer failed(int status, const char* error) { return {status, lapilli::json::stringify(Json{{"error", error}})}; }

} // namespace

RelayControl::RelayControl(const std::shared_ptr<ServiceLink>& link, const PeerPlace& control) : caller_(link, kControlPeer, control), peer_(link->peer(kSelfService, control)) {}

ControlAnswer RelayControl::ask(std::uint16_t operation, const Json& params) const {
	if (!SingleCaller::carries(params)) return failed(400, "invalid_body");	//UTF-8 でない本文など
	const auto answer = caller_.call(operation, params, kRunRelayWait);
	if (answer.body) {
		const auto body = from_portus(*answer.body);
		const auto status = body.find("status");
		const auto text = body.find("body");
		if (status == body.end() || !status->is_number_integer() || text == body.end() || !text->is_string()) return failed(504, "control_no_answer");
		return {status->get<int>(), text->get<std::string>()};
	}
	if (answer.refused) {
		//どの断りでも、台帳は何も変えていない
		if (answer.refused->code == std::to_underlying(DelegationError::invalid_argument)) return failed(400, "invalid_body");
		if (answer.refused->code == std::to_underlying(DelegationError::busy) || answer.refused->code == std::to_underlying(DelegationError::unavailable)) return failed(503, "control_unavailable");
		return failed(503, "control_refused");
	}
	return answer.lost == celeritas::Lost::NotSent ? failed(503, "control_unreachable") : failed(504, "control_no_answer");
}

ControlAnswer RelayControl::launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) {
	return ask(kRunRelayLauncher, Json{{"call", std::string(session_runs::name_of(call))}, {"site", site}, {"token", token}, {"body", body}});
}
ControlAnswer RelayControl::attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) {
	return ask(kRunRelayAttempt, Json{{"call", std::string(session_runs::name_of(call))}, {"proof", proof}, {"body", body}});
}
ControlAnswer RelayControl::recover(const std::string& body) { return ask(kRunRelayAttempt, Json{{"call", kRunRelayRecover}, {"proof", ""}, {"body", body}}); }
ControlAnswer RelayControl::put(RelayCall call, const std::string& body) {
	if (call == RelayCall::Think) return {503, R"({"error":"thinking_not_open"})"};	//この道には操作が無い
	if (call == RelayCall::Loop) return {503, R"({"error":"loop_not_open"})"};
	if (call == RelayCall::Review) return {503, R"({"error":"review_not_open"})"};
	return ask(call == RelayCall::State ? kRunRelayState : kRunRelayHarness, Json{{"body", body}});
}

} // namespace concordia::worker
