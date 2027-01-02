// Domain: federation-join
// @spec 拠点からの接続の申請 / 5. 認める画面
#pragma once
#include "web_sso/operator_identity.hpp"
#include "web_sso/session.hpp"

namespace concordia::federation_join {

// Local policy for the HTML projection only. Never derived from a browser request.
// CernereLink independently checks issuer, project, owner, current membership and revocation.
inline bool owner_view(const std::string& screen, const std::string& view, const std::string& host,
	const std::string& owner, const web_sso::EnterpriseSession& who, std::int64_t now) noexcept {
	try {
		if (who.organization_role != "cc:screen:fronts" || who.user_id != owner || !web_sso::operator_uuid(owner) ||
			!web_sso::operator_uuid(who.organization_id) || !(who.expires_at > static_cast<double>(now))) return false;
		auto existing = lapilli::json::parse_strict(screen, {{2048, 32, 3}});
		const auto permission = lapilli::json::parse_strict(view, {{2048, 32, 3}});
		if (!existing.is_object() || existing.size() != 7 || existing.at("host") != host || existing.at("userId") != owner ||
			existing.at("scope") != "cc:screen:fronts" || existing.at("tenantKind") != "organization" ||
			existing.at("tenantId") != who.organization_id || !existing.at("issuer").is_string() ||
			!existing.at("expiresAt").is_number_integer() || !permission.at("expiresAt").is_number_integer()) return false;
		const auto end = permission.at("expiresAt").get<std::int64_t>();
		if (end <= now || end > existing.at("expiresAt").get<std::int64_t>()) return false;
		existing["scope"] = "cc:screen:joins";
		existing["expiresAt"] = end;
		return permission == existing;
	} catch (...) {
		return false;
	}
}

} // namespace concordia::federation_join
