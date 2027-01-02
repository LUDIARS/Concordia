// Domain: web-access
#include "web_sso/gate.hpp"

#include <lapilli/text.hpp>

#include <chrono>

namespace concordia::web_sso {

namespace {

GateDecision deny(int status, std::string reason, std::optional<std::string> set_cookie = std::nullopt) {
	GateDecision decision;
	decision.kind = GateDecision::Kind::Deny;
	decision.status = status;
	decision.reason = std::move(reason);
	decision.set_cookie = std::move(set_cookie);
	return decision;
}

GateDecision admit(const EnterpriseSession& session, const std::string& project_key) {
	if (session.project_key != project_key) return deny(403, "別のアプリ向けの企業セッションです");
	if (!role_allowed(session.organization_role)) return deny(403, "公開ホストは組織の owner / admin だけが使えます");
	GateDecision decision;
	decision.kind = GateDecision::Kind::Allow;
	decision.session = session;
	return decision;
}

GateDecision unavailable() { return deny(503, "Cernere に確認できないため公開ホストからは開けません"); }

std::int64_t now_seconds() {
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

GateDecision decide_access(const HeaderReader& header, const GateOptions& options) {
	if (!is_public_request(options.public_host, header)) return GateDecision{};
	const std::string cookie_token = read_sso_cookie(header("cookie"));
	bool stale_cookie = false;

	if (!cookie_token.empty()) {
		try {
			return admit(options.client->verify(cookie_token), options.project_key);
		} catch (const CernereRejected&) {
			stale_cookie = true;
		} catch (const std::exception&) {
			return unavailable();
		}
	}

	const std::string assertion = lapilli::text::js_trim(header("cf-access-jwt-assertion").value_or(""));
	const std::optional<std::string> cleared = stale_cookie ? std::optional<std::string>(clear_sso_cookie()) : std::nullopt;
	if (!options.allow_login || assertion.empty()) return deny(401, "Cloudflare でログインしてから開いてください", cleared);
	LoginResult login;
	try {
		login = options.client->login(assertion);
	} catch (const CernereRejected&) {
		return deny(403, "Cernere がこのログインを認めませんでした", cleared);
	} catch (const std::exception&) {
		return unavailable();
	}
	auto decision = admit(login.session, options.project_key);
	if (decision.kind == GateDecision::Kind::Deny) {
		decision.set_cookie = cleared;
		return decision;
	}
	const std::int64_t now = options.now ? options.now() : now_seconds();
	decision.set_cookie = sso_cookie(login.enterprise_token, login.session.expires_at - static_cast<double>(now));
	return decision;
}

GateDecision decide_linked_access(const HeaderReader& header, std::string_view public_host, SessionClient& client) {
	if (!is_public_request(public_host, header)) return GateDecision{};
	const std::string token = read_sso_cookie(header("cookie"));
	if (token.empty()) return deny(401, "Cernere でログインしてから開いてください");
	GateDecision decision;
	try {
		decision.session = client.verify(token);
	} catch (const CernereRejected&) {
		return deny(401, "ログインの期限が切れたか、取り消されました。もう一度ログインしてください", clear_sso_cookie());
	} catch (const std::exception&) {
		return unavailable();
	}
	decision.kind = GateDecision::Kind::Allow;
	return decision;
}

} // namespace concordia::web_sso
