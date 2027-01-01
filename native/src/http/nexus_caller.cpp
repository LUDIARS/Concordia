// Domain: http-interface
#include "http/nexus_caller.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"

#include <lapilli/text.hpp>

namespace concordia::http {

NexusCaller authenticate_nexus(federation::SitesRepo* sites, const lapilli::http::ServerRequest& request, const RequestContext& context) {
	if (context.public_side) return {std::nullopt, error_response(403, "not_public")};
	if (!federation::is_allowed_federation_remote(request.remote_address)) return {std::nullopt, error_response(403, "remote_not_allowed")};
	if (!sites) return {std::nullopt, error_response(503, "nexus_unavailable")};
	const auto site = request.header(kNexusSiteHeader);
	const auto authorization = request.header("authorization");
	if (!site || !authorization) return {std::nullopt, error_response(401, "unauthorized")};
	const std::string site_id = lapilli::text::js_trim(*site);
	const std::string auth = lapilli::text::js_trim(*authorization);
	constexpr std::string_view kBearer = "Bearer ";
	if (auth.size() <= kBearer.size() || auth.compare(0, kBearer.size(), kBearer) != 0) return {std::nullopt, error_response(401, "unauthorized")};
	if (!sites->verify_token(site_id, std::string_view(auth).substr(kBearer.size()))) return {std::nullopt, error_response(401, "unauthorized")};
	//申請から入った拠点は、つなぐ事だけを任せてある (spec/feature/federation-join.md)
	if (!sites->allows(site_id, "reports")) return {std::nullopt, error_response(403, "scope_not_allowed")};
	return {site_id, std::nullopt};
}

lapilli::http::ServerResponse invalid_report(const std::string& detail) {
	return json_response(400, lapilli::Json{{"error", "invalid_body"}, {"detail", detail}});
}

} // namespace concordia::http
