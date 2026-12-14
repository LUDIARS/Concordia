#include "http/nexus_routes.hpp"

#include "federation/transport_policy.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/nexus";
constexpr std::string_view kObservations = "/v1/nexus/observations";
constexpr std::string_view kCards = "/v1/nexus/cards";

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

ServerResponse invalid(const std::string& detail) {
	Json body = Json::object();
	body["error"] = "invalid_body";
	body["detail"] = detail;
	return json(400, body);
}

//拠点のトークンで名乗った Nexus の拠点 ID。断るなら応答
struct Caller {
	std::optional<std::string> site_id;
	std::optional<ServerResponse> rejection;
};

Caller authenticate(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (context.public_side) return {std::nullopt, error(403, "not_public")};
	if (!federation::is_allowed_federation_remote(request.remote_address)) return {std::nullopt, error(403, "remote_not_allowed")};
	if (!deps.sites) return {std::nullopt, error(503, "nexus_unavailable")};
	const auto site = request.header(kNexusSiteHeader);
	const auto authorization = request.header("authorization");
	if (!site || !authorization) return {std::nullopt, error(401, "unauthorized")};
	const std::string site_id = lapilli::text::js_trim(*site);
	const std::string auth = lapilli::text::js_trim(*authorization);
	constexpr std::string_view kBearer = "Bearer ";
	if (auth.size() <= kBearer.size() || auth.compare(0, kBearer.size(), kBearer) != 0) return {std::nullopt, error(401, "unauthorized")};
	if (!deps.sites->verify_token(site_id, std::string_view(auth).substr(kBearer.size()))) return {std::nullopt, error(401, "unauthorized")};
	return {site_id, std::nullopt};
}

template <class T>
Json nullable(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

Json observation_json(const nexus::ObservationStore::Entry& entry, std::int64_t now) {
	const auto& o = entry.observation;
	Json out = Json::object();
	out["nativeSessionId"] = o.native_session_id;
	out["provider"] = o.provider;
	out["environment"] = o.environment;
	out["state"] = o.state;
	out["revision"] = o.revision;
	out["observedAt"] = o.observed_at;
	out["lictor"] = o.lictor;
	out["projectKey"] = nullable(o.project_key);
	out["taskKeys"] = o.task_keys;
	out["prUrl"] = nullable(o.pr_url);
	out["receivedAt"] = shared::format_iso_ms(entry.received_at_ms);
	out["stale"] = now - entry.received_at_ms > nexus::kStaleAfterMs;
	return out;
}

ServerResponse view(const NexusRouteDeps& deps, const RequestContext& context) {
	if (!deps.observations) return error(503, "nexus_unavailable");
	const auto now = deps.now_ms();
	Json sites = Json::array();
	for (const auto& site : deps.observations->view(now)) {
		const std::string owner = nexus::owner_for(deps.owners, site.site_id);
		if (!hub::can_see(context.viewer, owner)) continue;
		Json observations = Json::array();
		for (const auto& entry : site.entries) observations.push_back(observation_json(entry, now));
		Json item = Json::object();
		item["site_id"] = site.site_id;
		item["observations"] = std::move(observations);
		sites.push_back(std::move(item));
	}
	Json body = Json::object();
	body["sites"] = std::move(sites);
	return json(200, body);
}

ServerResponse receive_observations(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.observations) return error(503, "nexus_unavailable");
	const auto parsed = nexus::parse_observation_report(request.body);
	if (!parsed.value) return invalid(parsed.error);
	const auto result = deps.observations->apply(site_id, *parsed.value, deps.now_ms());
	Json body = Json::object();
	body["ok"] = true;
	body["accepted"] = result.accepted;
	body["ignored"] = result.ignored;
	body["removed"] = result.removed;
	return json(200, body);
}

ServerResponse receive_cards(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.cards) return error(503, "cards_unavailable");
	const auto parsed = nexus::parse_card_report(request.body);
	if (!parsed.value) return invalid(parsed.error);
	const auto result = nexus::sync_cards(*deps.cards, site_id, nexus::owner_for(deps.owners, site_id), *parsed.value, deps.now_ms(), deps.new_id);
	Json body = Json::object();
	body["ok"] = true;
	body["opened"] = result.opened;
	body["refreshed"] = result.refreshed;
	body["closed"] = result.closed;
	return json(200, body);
}

} // namespace

std::optional<ServerResponse> handle_nexus(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == kObservations && read) return view(deps, context);
	if ((path == kObservations || path == kCards) && request.method == "POST") {
		auto caller = authenticate(deps, request, context);
		if (caller.rejection) return std::move(*caller.rejection);
		return path == kObservations ? receive_observations(deps, request, *caller.site_id) : receive_cards(deps, request, *caller.site_id);
	}
	if (path == kObservations || path == kCards) return error(405, "method_not_allowed");
	return error(404, "not_found");
}

} // namespace concordia::http
