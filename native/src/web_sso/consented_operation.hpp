// Domain: web-access. CC-AUTH-02. No direct trust in a wire assertion.
#pragma once
#include "business_grant.hpp"
#include <optional>
#include <set>
#include <utility>

namespace concordia::web_sso::consented {
using lapilli::Json;
using I = std::int64_t;
constexpr I max_number = 9007199254740991LL;
inline bool id(const Json& v) {
    if (!v.is_string()) return false;
    const auto& s=v.get_ref<const std::string&>();
    return !s.empty() && s.size()<=256 &&
        s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:_-")==s.npos;
}
inline bool integer(const Json& v, I lo=0) {
    return v.is_number_integer() && v>=lo && v<=max_number && v.get<I>()>=lo;
}
inline bool fields(const Json& v,std::initializer_list<const char*> names) {
    if(!v.is_object() || v.size()!=names.size()) return false;
    for(auto n:names) if(!v.contains(n)) return false;
    return true;
}
// JSON numeric equality also treats 1.0 as 1. Require integer types on
// both sides of every comparison of a signed counter or amount.
inline bool integral_snapshot(const Json& v) {
    if(v.is_number())return integer(v);
    if(v.is_structured())for(const auto& part:v)if(!integral_snapshot(part))return false;
    return true;
}
// Independent server-side records. The caller must load these from the approved
// registration, authenticated Cr session and observed receiver, never the proof.
struct Context {
    OperatorTarget pin;
    Json login,current,consent,binding,request;
    business::Subject owner;
    std::string peer,key,actor,recipient,scope;
    std::uint16_t operation{},version{};
    business::Link bound,observed;
    bool verified_sender{},online{},approved{},enabled{},route_permitted{},open{};
    I now_ms{};
};
struct Verified {
    Json claims;
    I issued_ms{},expires_ms{};
};
class SignedAdapter;
class Operation {
    friend class SignedAdapter;
    Verified proof_;
    // Capture the exact receiver instance at signature verification. Even a
    // recycled connection ID from a later handshake cannot move this proof.
    business::Link link_;
    Operation(Verified v,business::Link link): proof_(std::move(v)),link_(std::move(link)) {}
public:
    const Json& claims() const {return proof_.claims;}
    I expiry() const {return proof_.expires_ms;}
    bool permits(const Context& e) const noexcept {
        try {
            const auto& p=proof_.claims;
            const auto& c=p.at("consent");
            const auto& i=p.at("intent");
            const auto& b=p.at("binding");
            auto l=e.bound.lock(), r=e.observed.lock(), captured=link_.lock();
            if (!l || captured!=l || captured.owner_before(l) || l.owner_before(captured) ||
                l!=r || l.owner_before(r) || r.owner_before(l) ||
                !e.open || !e.verified_sender || !e.online || !e.approved ||
                !e.enabled || !e.route_permitted || e.now_ms<=0 ||
                !matches_operator(e.pin,e.login,e.current,e.now_ms/1000)) return false;
            if(!integral_snapshot(e.request) || !integral_snapshot(e.binding) || !integral_snapshot(e.consent) ||
               !fields(p,{"typ","iss","sub","aud","jti","iat","exp","consent","binding","intent",
                 "authEpoch","mfaRevision","credentialGeneration","revocationGeneration","authExpiresAt","kid"}) ||
               p.at("typ")!="cc.business.v2" || !id(p.at("jti")) || !id(p.at("kid")) ||
               p.at("iss")!=e.pin.issuer || p.at("sub")!=e.pin.user || p.at("aud")!=e.recipient ||
               e.owner!=business::Subject{e.pin.issuer,e.pin.user,e.pin.kind,e.pin.tenant}) return false;
            for(auto name:{"authEpoch","mfaRevision","credentialGeneration","authExpiresAt"})
                if(!integer(p.at(name)) || p.at(name)!=e.current.at(name)) return false;
            if(p.at("revocationGeneration")!=e.current.at("revocationGeneration") ||
               !fields(c,{"consentId","revision","issuer","userId","tenantKind","tenantId","membershipRole",
                    "projectKey","recipient","actor","service","peerKey","route","scopes","dataClass",
                    "currency","maxMicros","maxUses","expiresAt"}) ||
               c!=e.consent || b!=e.binding || i!=e.request) return false;
            for(auto n:{"issuer","userId","tenantKind","tenantId","membershipRole","projectKey"})
                if(c.at(n)!=e.current.at(n))return false;
            for(auto n:{"consentId","recipient","actor","service","peerKey","dataClass","currency"})
                if(!id(c.at(n)))return false;
            if(c.at("actor")!=e.actor || c.at("service")!=e.peer || c.at("peerKey")!=e.key ||
               c.at("recipient")!=e.recipient || !integer(c.at("revision"),1) ||
               !integer(c.at("maxMicros")) || !integer(c.at("maxUses"),1) ||
               !integer(c.at("expiresAt"),1)) return false;
            const auto& currency=c.at("currency").get_ref<const std::string&>();
            if(currency.size()!=3 || currency.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ")!=currency.npos)
                return false;
            const auto& route=c.at("route");
            if(!fields(route,{"site","runner","provider","profile","model","project","contract"}))return false;
            for(const auto& v:route) if(!id(v))return false;
            if(!fields(b,{"generation","connectionId","senderId"}) || !integer(b.at("generation"),1) ||
               !id(b.at("connectionId")) || !id(b.at("senderId")))return false;
            if(!fields(i,{"requestId","scope","operation","version","task","run","attempt","resource","limitMicros"}) ||
               !id(i.at("requestId")) || !id(i.at("resource")) || !integer(i.at("limitMicros")) ||
               i.at("limitMicros")>c.at("maxMicros") || !integer(i.at("operation"),1) ||
               !integer(i.at("version"),1) || i.at("operation")!=e.operation || i.at("version")!=e.version ||
               i.at("scope")!=e.scope || !c.at("scopes").is_array())return false;
            std::set<std::string> seen;
            for(const auto& v:c.at("scopes")){
                if((v!="nexus:delegate" && v!="nexus:read" && v!="nexus:connect") ||
                   !seen.insert(v.get<std::string>()).second)return false;
            }
            if(!seen.contains(e.scope))return false;
            const bool work=e.scope=="nexus:delegate";
            for(auto n:{"task","run","attempt"}) if(work?!id(i.at(n)):!i.at(n).is_null())return false;
            if(!work && i.at("limitMicros")!=0)return false;
            const auto start=proof_.issued_ms, end=proof_.expires_ms;
            if(start<=0 || start>e.now_ms || end<=e.now_ms || end-start>30000 ||
               start/1000<e.current.at("authTime").get<I>())return false;
            const auto until=(end-1)/1000;
            return until<c.at("expiresAt").get<I>() && until<p.at("authExpiresAt").get<I>() &&
                until<e.current.at("expiresAt").get<I>();
        } catch (...) {return false;}
    }
};
} // namespace concordia::web_sso::consented
