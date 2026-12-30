// Domain: http-interface
// @implements SPEC-CC-WORKER-GATE-LOOP
#include "http/loop_call.hpp"

namespace concordia::http {

using lapilli::Json;

session_runs::CallAnswer answer_loop_call(const LoopCallDeps& deps, const std::string& site, const std::string& body) {
	if (!deps.loop.view.enabled) return session_runs::error_answer(503, "nexus_loop_disabled");
	const auto ask = lapilli::json::try_parse(body);
	if (!ask || !ask->is_object() || ask->size() != 3 || ask->value("contract", Json()) != Json(kLoopContract) || !ask->contains("params") || !ask->value("op", Json()).is_string()) {
		return session_runs::error_answer(400, "invalid_body");
	}
	const auto op = ask->at("op").get<std::string>();
	const auto params = lapilli::json::stringify(ask->at("params"));
	const auto told = [](const lapilli::http::ServerResponse& response) { return session_runs::CallAnswer{response.status, lapilli::json::parse(response.body)}; };
	if (op == "status") return told(take_loop(deps.loop, site, LoopReport::Status, params));
	if (op == "claim") return told(take_loop(deps.loop, site, LoopReport::Claim, params));
	if (op == "results") return told(take_loop(deps.loop, site, LoopReport::Results, params));
	if (op == "settings") return told(take_settings(deps.settings, site, params));
	if (op == "cards") return told(take_cards(deps.nexus, site, params));
	if (op == "answers") return told(pending_answers(deps.nexus, site));
	if (op == "ack") return told(ack_answers(deps.nexus, site, params));
	return session_runs::error_answer(404, "not_found");
}

} // namespace concordia::http
