// Domain: http-interface
// @spec Nexus → Cc の観測とカードの受け口 (v1) / 11. オートループ
#include "http/auto_loop_routes.hpp"

#include "auto_loop/answer.hpp"
#include "http/admin_guard.hpp"
#include "http/nexus_caller.hpp"

#include <utility>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kNexusRoot = "/v1/nexus/loop";
constexpr std::string_view kAdminRoot = "/v1/admin/auto-loop";
constexpr std::size_t kReleaseLimit = 4 * 1024;
constexpr const char* kMoved = "the loop and its switches live in each Nexus; Cc only keeps its state (plan decision 87)";

ServerResponse private_json(const Json& body) {
	auto response = json_response(200, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

//Nexus は「人が承認した」と名乗るだけなので、その拠点のカードへの返事が Cc に残っていて、承認と読めるかを確かめる
bool is_approved(const AutoLoopRouteDeps& deps, const std::string& site_id, const std::string& card_id) {
	const auto answer = deps.answers ? deps.answers->latest(site_id, card_id) : std::nullopt;
	return answer && auto_loop::read_answer(answer->answer) == auto_loop::Decision::Approve;
}

ServerResponse claim(const AutoLoopRouteDeps& deps, const std::string& site_id, const std::string& body) {
	const auto parsed = auto_loop::parse_claim(body);
	if (!parsed.value) return invalid_report(parsed.error);
	const auto answer = [](bool granted, std::string_view reason) { return json_response(200, Json{{"ok", true}, {"granted", granted}, {"reason", granted ? Json(nullptr) : Json(std::string(reason))}}); };
	//Nexus の側の守りが外れていても、認められていない拠点には渡さない
	if (!deps.settings_approved || !deps.settings_approved(site_id)) return answer(false, "settings_not_approved");
	if (parsed.value->card_id && !is_approved(deps, site_id, *parsed.value->card_id)) return answer(false, "approval_not_found");
	const auto refusal = deps.view.store->claim(site_id, *parsed.value);
	return answer(refusal == auto_loop::Refusal::None, auto_loop::name_of(refusal));
}

ServerResponse receive(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	auto caller = authenticate_nexus(deps.sites, request, context);
	if (caller.rejection) return std::move(*caller.rejection);
	return take_loop(deps, *caller.site_id, rest == "claims" ? LoopReport::Claim : rest == "results" ? LoopReport::Results : LoopReport::Status, request.body);
}

ServerResponse release(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (auto rejected = human_proof(context).rejection) return std::move(*rejected);
	if (request.body.size() > kReleaseLimit) return error_response(413, "too_large");
	const auto body = lapilli::json::try_parse(request.body);
	const auto text = [&](const char* key) -> std::optional<std::string> {
		if (!body || !body->is_object() || body->size() != 2 || !body->contains(key) || !body->at(key).is_string()) return std::nullopt;
		return body->at(key).get<std::string>();
	};
	const auto site_id = text("site_id");
	const auto claim_id = text("claim_id");
	if (!site_id || !claim_id) return error_response(400, "invalid_body");
	using Release = auto_loop::Store::Release;
	switch (deps.view.store->release(*site_id, *claim_id)) {
	case Release::Released: return json_response(200, Json{{"ok", true}});
	case Release::StillHeld: return error_response(409, "still_held");
	case Release::NotFound: break;
	}
	return error_response(404, "claim_not_found");
}

ServerResponse admin(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& rest) {
	if (auto rejected = admin_rejection(request, context)) return std::move(*rejected);
	const bool releases = rest == "claims/release";
	if (!rest.empty() && !releases) return json_response(404, Json{{"error", "not_ported"}, {"detail", kMoved}});
	if (request.method != "POST" && releases) return error_response(405, "method_not_allowed");
	if (!is_read(request) && !releases) return error_response(405, "method_not_allowed");
	if (!deps.view.store) return error_response(503, "nexus_loop_unavailable");
	return releases ? release(deps, request, context) : private_json(auto_loop::admin_loop_json(deps.view));
}

} // namespace

ServerResponse take_loop(const AutoLoopRouteDeps& deps, const std::string& site_id, LoopReport kind, const std::string& body) {
	if (!deps.view.enabled) return error_response(503, "nexus_loop_disabled");
	if (!deps.view.store) return error_response(503, "nexus_loop_unavailable");
	if (kind == LoopReport::Claim) return claim(deps, site_id, body);
	if (kind == LoopReport::Results) {
		const auto parsed = auto_loop::parse_results(body);
		if (!parsed.value) return invalid_report(parsed.error);
		const auto done = deps.view.store->finish(site_id, *parsed.value);
		return json_response(200, Json{{"ok", true}, {"recorded", done.recorded}, {"notHeld", done.not_held}});
	}
	const auto parsed = auto_loop::parse_loop_report(body);
	if (!parsed.value) return invalid_report(parsed.error);
	return json_response(200, Json{{"ok", true}, {"notHeld", deps.view.store->put_report(site_id, body, *parsed.value)}});
}

std::optional<ServerResponse> handle_auto_loop(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (const auto rest = path_below(request.path, kAdminRoot)) return admin(deps, request, context, *rest);
	const auto rest = path_below(request.path, kNexusRoot);
	if (!rest) return std::nullopt;
	const bool known = rest->empty() || *rest == "claims" || *rest == "results";
	if (!known) return error_response(404, "not_found");
	if (request.method == "POST") return receive(deps, request, context, *rest);
	if (!rest->empty() || !is_read(request)) return error_response(405, "method_not_allowed");
	if (!context.viewer.user_id) {
		if (auto rejected = viewer_rejection(request, context)) return std::move(*rejected);
	}
	if (!deps.view.store) return error_response(503, "nexus_loop_unavailable");
	return private_json(auto_loop::own_loop_json(deps.view, context.viewer));
}

} // namespace concordia::http
