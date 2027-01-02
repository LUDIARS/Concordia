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

// Only the authenticated project channel supplies answer and identity.
// A begin response has no authority to change a pending row.
inline JoinStep join_decision(const lapilli::Json& answer, const lapilli::Json& identity,
        const std::string& host, const std::string& join, const std::string& request,
        bool begin, std::int64_t now) {
    const auto reject = [] { throw CernereRejected("Join verification required"); };
    for (const auto* key : {"issuer","projectKey","userId","tenantId","tenantKind","revocationGeneration"})
        if (answer.at(key) != identity.at(key)) reject();
    if (identity.at("tenantKind") != "organization" || identity.at("membershipRole") != "owner" ||
        answer.at("host") != host || answer.at("scope") != "cc:join:approve" ||
        answer.at("action") != "joins.approve" || answer.at("aud") != "cc" ||
        answer.at("joinId") != join || answer.at("requestId") != request ||
        !answer.at("expiresAt").is_number_integer()) reject();
    auto end = answer.at("expiresAt").get<std::int64_t>();
    if (now >= end || end > identity.at("expiresAt").get<std::int64_t>()) reject();
    if (begin) {
        if (answer.at("state") != "pending" || end > now + 300) reject();
        return {identity.at("issuer").get<std::string>() + "/concordia/join-approval#" + request, 0};
    }
    if (answer.at("state") != "consumed" || answer.at("method") != "passkey" ||
        !answer.at("verifiedAt").is_number_integer()) reject();
    const auto step = answer.at("verifiedAt").get<std::int64_t>();
    if (step <= now - 30 || step > now || end > step + 30) reject();
    return {"", end * 1000};
}
} // namespace concordia::web_sso
