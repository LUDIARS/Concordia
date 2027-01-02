// Domain: web-access
// @spec CC-AUTH-01, SPEC-CC-FEDERATION-JOIN-SCREENS
#pragma once
#include "web_sso/operator_identity.hpp"
#include "web_sso/session.hpp"

namespace concordia::web_sso {
struct JoinStep {
    std::string confirmation_url;
    std::int64_t until_ms = 0;
};

inline bool approval_ref(const std::string& id) noexcept {
    return id.size() == 64 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

inline lapilli::Json join_payload(const std::string& token, const std::string& id, const std::string& approval) {
    lapilli::Json request{{"operatorToken",token},{"requestId",id}};
    if (!approval.empty()) {
        if (!approval_ref(approval)) throw CernereRejected("Invalid approval reference");
        request["approvalId"] = approval;
    }
    return request;
}

// Only the registered project connection supplies answer and identity. A
// pending reference is a locator, never an authorization to write.
inline JoinStep join_decision(const lapilli::Json& answer, const lapilli::Json& identity,
        const std::string& join, bool begin, std::int64_t now) {
    const auto reject = [] { throw CernereRejected("Join verification required"); };
    if (!answer.is_object() || !answer.contains("expiresAt") || !answer.at("expiresAt").is_number_integer() ||
        identity.at("tenantKind") != "organization" || identity.at("membershipRole") != "owner") reject();
    const auto end = answer.at("expiresAt").get<std::int64_t>();
    if (now >= end || end > now + (begin ? 300 : 60) || end > identity.at("expiresAt").get<std::int64_t>()) reject();
    if (begin) {
        const auto ref = answer.at("approvalId").get<std::string>();
        const auto url = identity.at("issuer").get<std::string>() + "/connect/join?approvalId=" + ref;
        if (answer.size() != 3 || !approval_ref(ref) || answer.at("approvalUrl") != url) reject();
        return {url, 0};
    }
    for (const auto* key : {"issuer","projectKey","userId","tenantId","tenantKind"})
        if (answer.at(key) != identity.at(key)) reject();
    if (answer.size() != 10 || answer.at("approved") != true || answer.at("aud") != "cc" ||
        answer.at("scope") != "cc:join:approve" || answer.at("requestId") != join) reject();
    return {"", end * 1000};
}
} // namespace concordia::web_sso
