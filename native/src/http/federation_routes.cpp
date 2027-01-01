// Domain: http-interface
#include "http/federation_routes.hpp"

#include "federation/protocol.hpp"
#include "federation/transport_policy.hpp"
#include "http/staff_routes.hpp"
#include "http/zod_check.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/federation";
constexpr std::string_view kSites = "/v1/federation/sites";
constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

template <class T>
Json nullable(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

ServerResponse list(const FederationSiteRouteDeps& deps) {
	const auto online = deps.connected_sites ? deps.connected_sites() : std::vector<std::string>{};
	Json sites = Json::array();
	for (const auto& row : deps.sites->list()) {
		const bool live = std::find(online.begin(), online.end(), row.site_id) != online.end();
		Json site = Json::object();
		site["site_id"] = row.site_id;
		site["name"] = nullable(row.name);
		site["status"] = row.status;
		site["connection"] = live ? "online" : "offline";
		site["connected_at"] = live ? nullable(row.last_connected_at) : Json(nullptr);
		site["last_seen_at"] = nullable(row.last_seen_at);
		site["last_connected_at"] = nullable(row.last_connected_at);
		site["site_version"] = nullable(row.site_version);
		site["departments"] = row.departments;
		site["villa_pc_id"] = nullable(row.villa_pc_id);
		site["created_at"] = row.created_at;
		site["revoked_at"] = nullable(row.revoked_at);
		if (row.scope) site["scope"] = *row.scope;	//申請から入った拠点だけ
		sites.push_back(std::move(site));
	}
	Json body = Json::object();
	//口を立てていなければここへは来ない (503)
	body["listener_enabled"] = true;
	body["sites"] = std::move(sites);
	return json(200, body);
}

ServerResponse create(const FederationSiteRouteDeps& deps, const ServerRequest& request) {
	const Json body = zod::read_body(request, kBodyLimit);
	zod::Issues issues;
	if (!body.is_object()) {
		issues.form.push_back("Expected object, received " + zod::zod_type(body));
		return issues.response();
	}
	//site_id: z.string().regex(SITE_ID_PATTERN, "...")
	std::optional<std::string> site_id;
	const auto id_it = body.find("site_id");
	if (id_it == body.end()) {
		issues.field("site_id", "Required");
	} else if (!id_it->is_string()) {
		issues.field("site_id", "Expected string, received " + zod::zod_type(*id_it));
	} else if (!federation::is_site_id(id_it->get<std::string>())) {
		issues.field("site_id", "site_id must match [a-z0-9][a-z0-9-]{1,63}");
	} else {
		site_id = id_it->get<std::string>();
	}
	//name: z.string().max(200).nullable().optional()
	std::optional<std::string> name;
	const auto name_it = body.find("name");
	if (name_it != body.end() && !name_it->is_null()) {
		name = zod::check_string(body, "name", false, false, std::nullopt, 200, issues);
	}
	if (!issues.empty()) return issues.response();
	auto token = deps.sites->create(*site_id, name);
	if (!token) {
		Json conflict = Json::object();
		conflict["error"] = "site_exists";
		conflict["site_id"] = *site_id;
		return json(409, conflict);
	}
	Json out = Json::object();
	out["ok"] = true;
	out["site_id"] = *site_id;
	out["token"] = std::move(*token);
	return json(201, out);
}

ServerResponse revoke(const FederationSiteRouteDeps& deps, const std::string& site_id) {
	if (!deps.sites->revoke(site_id)) {
		Json body = Json::object();
		body["error"] = "site_not_found_or_already_revoked";
		body["site_id"] = site_id;
		return json(404, body);
	}
	if (deps.disconnect_site) deps.disconnect_site(site_id);
	Json body = Json::object();
	body["ok"] = true;
	body["site_id"] = site_id;
	return json(200, body);
}

ServerResponse moved_to_nexus() {
	Json body = Json::object();
	body["error"] = "not_found";
	body["reason"] = "C++ 版の Cc にはこの口がありません (Nexus 側の役割か、env で設定する項目です)。";
	return json(404, body);
}

} // namespace

std::optional<ServerResponse> handle_federation_sites(const FederationSiteRouteDeps& deps, const ServerRequest& request,
	const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == kRoot) {
		if (!read) return error(405, "method_not_allowed");
		const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
		if (!context.viewer.is_admin && !local) return error(403, "loopback_only");
		if (!deps.sites) return error(503, "federation_unavailable");
		return list(deps);
	}
	if (path == kSites) {
		if (request.method != "POST") return error(404, "not_found");
		if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
		if (!deps.sites) return error(503, "federation_unavailable");
		return create(deps, request);
	}
	//"/v1/federation/sites/:id/revoke"
	if (path.rfind(std::string(kSites) + "/", 0) == 0) {
		const std::string_view rest = path.substr(kSites.size() + 1);
		const auto slash = rest.find('/');
		if (slash != std::string_view::npos && slash > 0 && rest.substr(slash + 1) == "revoke") {
			if (request.method != "POST") return error(404, "not_found");
			if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
			if (!deps.sites) return error(503, "federation_unavailable");
			const auto raw = rest.substr(0, slash);
			const auto decoded = lapilli::url::decode_uri_component(raw);
			return revoke(deps, decoded ? *decoded : std::string(raw));
		}
	}
	return moved_to_nexus();
}

} // namespace concordia::http
