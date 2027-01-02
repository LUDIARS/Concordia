// Domain: web-access. Integration adapter against the fixed Cr core, not an issuer.
#pragma once
#include "consented_operation.hpp"
#include <core/paseto.hpp>
#include <core/time.hpp>
namespace concordia::web_sso::consented {
class SignedAdapter {
    // Operator-approved key from the receiver's trust store. Never read keys from claims.
    const std::string kid_, public_;
public:
    SignedAdapter(std::string kid,std::string pinned):kid_(std::move(kid)),public_(std::move(pinned)){}
    std::optional<Operation> check(std::string_view proof,const Context& e)const noexcept {
        try {
            auto wire=cr::core::paseto::verify_v4_public(proof,public_);
            if(!wire.footer.empty())return {};
            auto p=lapilli::json::parse_strict(wire.message);
            if(p.at("kid")!=kid_)return {};
            cr::core::paseto::ConsumeOptions opt;
            opt.now_ms=e.now_ms;
            opt.audience=e.recipient; opt.issuer=e.pin.issuer; opt.subject=e.pin.user;
            cr::core::paseto::assert_claims(p,opt);
            auto time=[&](const char* key){return cr::core::parse_iso8601(p.at(key).get<std::string>()).value();};
            const auto t=time("iat"), end=time("exp");
            Operation op(Verified{std::move(p),t,end},e.bound);
            if(op.permits(e))return op;
        }catch(...){}
        return {};
    }
};
}
