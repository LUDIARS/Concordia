// Domain: web-access
#include "web_sso/session.hpp"

namespace concordia::web_sso {

using lapilli::Json;

namespace {
std::string text_of(const Json& object, const char* key) {
	if (!object.is_object()) return "";
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}
} // namespace

EnterpriseSession parse_session(const Json& value) {
	EnterpriseSession session;
	session.user_id = text_of(value, "userId");
	session.project_key = text_of(value, "projectKey");
	session.organization_id = text_of(value, "organizationId");
	session.organization_role = text_of(value, "organizationRole");
	if (value.is_object()) {
		const auto it = value.find("expiresAt");
		if (it != value.end() && it->is_number()) session.expires_at = it->get<double>();
	}
	if (session.user_id.empty() || session.project_key.empty() || session.expires_at == 0) {
		throw CernereRejected("Cernere returned an incomplete enterprise session");
	}
	return session;
}

LoginResult EnterpriseSessionClient::login(const std::string& assertion) {
	const Json result = channel_.request("enterprise", "login", Json{{"assertion", assertion}});
	const std::string token = text_of(result, "enterpriseToken");
	if (token.empty()) throw CernereRejected("Cernere returned no enterprise token");
	const auto session = result.is_object() && result.contains("session") ? result.at("session") : Json();
	return LoginResult{token, parse_session(session)};
}

EnterpriseSession EnterpriseSessionClient::verify(const std::string& enterprise_token) {
	return parse_session(channel_.request("enterprise", "verify", Json{{"enterpriseToken", enterprise_token}}));
}

void EnterpriseSessionClient::logout(const std::string& enterprise_token) {
	channel_.request("enterprise", "logout", Json{{"enterpriseToken", enterprise_token}});
}

} // namespace concordia::web_sso
