#pragma once
#include "federation/transport_policy.hpp"
#include "http/access.hpp"
#include <lapilli/text.hpp>

namespace concordia::http {
// Local operator only until a scoped agent credential is verified.
// Neither the transport peer nor a session/agent identifier proves identity.
inline bool direct_local(const lapilli::http::ServerRequest& request, const RequestContext& context) {
	if (context.public_side || !federation::is_loopback_address(request.remote_address)) return false;
	int admins = 0;
	for (const auto& field : request.headers) {
		const auto name = lapilli::text::ascii_lower(field.first);
		if (name == "x-concordia-admin-token" && ++admins > 1) return false;
		if (name == "origin" || name == "via" || name == "cookie" || name == "forwarded" || name == "x-real-ip" ||
			name.starts_with("x-forwarded-") || name.starts_with("cf-") || name.starts_with("cloudfront-") ||
			name.starts_with("sec-fetch-")) return false;
	}
	return true;
}
inline bool local_operator(const lapilli::http::ServerRequest& request, const RequestContext& context) {
	return direct_local(request, context) && context.admin_actor == web_sso::AdminActor::Allowed
		&& !request.header("authorization") && !request.header("x-concordia-session-id")
		&& !request.header("x-concordia-session-secret") && !request.header("x-excubitor-token");
}
} // namespace concordia::http
