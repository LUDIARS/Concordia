// Domain: web-access. Identity only. No implicit application role or ownership.
#pragma once
#include <lapilli/json.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace concordia::web_sso {
struct OperatorTarget {
    // All pins supplied by the approved service registration / prior authentication.
    std::string issuer, user, project, kind, tenant, role;
};
inline bool operator_uuid(std::string_view s) {
    if (s.size()!=36 || s[14]<'1' || s[14]>'8' || !std::string_view("89ab").contains(s[19])) return false;
    for (size_t i=0;i<36;++i) {
        const bool dash=i==8 || i==13 || i==18 || i==23;
        if (dash ? s[i]!='-' : !std::string_view("0123456789abcdef").contains(s[i])) return false;
    }
    return true;
}

// Both snapshots must come from the same authenticated Cr connection. No browser assertions.
inline bool matches_operator(const OperatorTarget& t, const lapilli::Json& login,
                             const lapilli::Json& verified, std::int64_t now) noexcept {
    try {
        if (!login.is_object() || !verified.is_object() || !t.issuer.starts_with("https://") ||
            t.issuer.size()<=8 || t.issuer.find_first_of("/?#@ ",8)!=std::string::npos ||
            t.project.empty() || !operator_uuid(t.user) || !operator_uuid(t.tenant)) return false;
        for (auto* name : {"issuer","userId","projectKey","role","scope","tenantKind","tenantId",
                           "membershipRole","revocationGeneration"}) {
            if (login.at(name)!=verified.at(name)) return false;
        }
        if (login.at("issuer")!=t.issuer || login.at("userId")!=t.user || login.at("projectKey")!=t.project ||
            login.at("scope")!="operator:identity" || login.at("role")!="admin" ||
            login.at("tenantKind")!=t.kind || login.at("tenantId")!=t.tenant ||
            !login.at("revocationGeneration").is_string() || login.at("revocationGeneration").get<std::string>().empty()) return false;
        if (t.kind=="personal") {
            if (t.tenant!=t.user || !t.role.empty() || !login.at("membershipRole").is_null()) return false;
        } else if (t.kind!="organization" || login.at("membershipRole")!=t.role ||
                   !(t.role=="owner" || t.role=="admin" || t.role=="maintainer" || t.role=="leader" || t.role=="member")) return false;
        for (auto* field : {"authTime","authExpiresAt","expiresAt","authEpoch","mfaRevision","credentialGeneration"}) {
            for (const auto* s : {&login,&verified}) {
                const auto& v=s->at(field);
                if (!v.is_number_integer() || v.get<std::int64_t>()<0 || v!=login.at(field)) return false;
            }
        }
        const auto start=login.at("authTime").get<std::int64_t>();
        const auto end=login.at("expiresAt").get<std::int64_t>();
        return start>0 && start<=now && now<end && end<=login.at("authExpiresAt").get<std::int64_t>() &&
               end-now<=43200;
    } catch (...) { return false; }
}
} // namespace concordia::web_sso
