// Domain: web-access. Synthetic snapshots and local Ct connection objects only.
#include "web_sso/business_grant.hpp"
#include <celeritas/operation.hpp>
#include <barrier>
#include <iostream>
#include <thread>
#include <vector>
using namespace concordia::web_sso::business;
namespace ct = celeritas;
static int checks = 0;
static void expect(bool ok, int line) {
    if (!ok) { std::cerr << "failed line " << line << '\n'; std::exit(1); }
    ++checks;
}
#define CHECK(test) expect((test), __LINE__)

struct Fixture {
    std::shared_ptr<ct::ConnectionState> link{std::make_shared<ct::ConnectionState>()};
    ct::Credentials ct_in;
    Evidence e{};
    Fixture(const Rule& r) {
        ct_in.connection = link;
        ct_in.connected_service = "peer";
        ct_in.connected_key = "synthetic-peer";
        ct_in.operation = 14;
        ct_in.contract_version = 1;
        e.now = 1000;
        e.pin = {"https://cr.example","11111111-1111-4111-8111-111111111111","project",
                 "organization","22222222-2222-4222-8222-222222222222","owner"};
        const auto& p = e.pin;
        e.owner = {p.issuer,p.user,p.kind,p.tenant};
        e.consenter = e.owner;
        e.session = {e.owner,p.project,p.role,"auth-1","rev-2",900,2000,1800,1,2,3};
        e.login = {{"issuer",p.issuer},{"userId",p.user},{"projectKey",p.project},{"role","admin"},
            {"tenantKind",p.kind},{"tenantId",p.tenant},{"membershipRole",p.role},
            {"scope","operator:identity"},{"authTime",900},{"authExpiresAt",2000},{"expiresAt",1800},
            {"authEpoch",1},{"mfaRevision",2},{"credentialGeneration",3},{"revocationGeneration","rev-2"}};
        e.verified = e.login;
        e.surface = r.surface;
        e.approved = {std::string(r.scope),std::string(r.audience),std::string(r.action),"registration-1",
                      "target-7","limits-v1",ct_in.operation,ct_in.contract_version};
        e.requested = e.approved;
        e.observed = {ct_in.connected_service,ct_in.connected_key,1};
        e.receiver = ct_in.connection;
        e.consent = "consent-1";
        e.consent_revision = 2;
        e.consent_end = 1100;
        e.cr_record = {"reference-1",e.consent,2,e.session,e.requested,e.observed,1000,r.once?1030:1060};
        e.cr_live = e.grant_active = e.active_consent = e.local_permission = e.peer_checked = true;
        e.open = ct_in.connection_open();
        e.human_screen = r.surface == Surface::human;
        e.nexus_route_allowed = r.surface == Surface::nexus;
        e.site_oauth_and_filter = r.surface == Surface::site;
        if (e.site_oauth_and_filter)
            e.registered=e.oauth={"site","registration-1","https://site.example","https://site.example/auth-callback.html"};
        e.step_up_for_intent = r.once;
    }
};
static bool denied(const Admission& a, const Evidence& e) { return !a.permits_nonmutating_intent(e); }
static void bad_intent(Intent i) {
    Fixture f(rules[8]);
    f.e.requested = f.e.approved = f.e.cr_record.intent = i;
    Admission a(f.e.cr_record,f.link);
    CHECK(!a.permits_nonmutating_intent(f.e) && !a.try_reserve_change(f.e));
}
int main() {
    static_assert(std::size(rules)==14);
    Evidence empty{};
    Admission blank({},{});
    CHECK(!blank.permits_nonmutating_intent(empty) && !blank.try_reserve_change(empty));
    for (const auto& r : rules) {
        Fixture f(r);
        const auto& orig = f.e;
        Admission a(orig.cr_record,f.link);
        auto reject = [&](auto corrupt) {
            auto e = orig;
            corrupt(e);
            CHECK(denied(a,e) && !a.try_reserve_change(e));
        };
        reject([](auto& e){ e.cr_live=false; });
        reject([](auto& e){ e.grant_active=false; });
        reject([](auto& e){ e.active_consent=false; });
        reject([](auto& e){ e.local_permission=false; });
        reject([](auto& e){ e.peer_checked=false; });
        reject([](auto& e){ e.open=false; });
        reject([](auto& e){ e.receiver.reset(); });
        reject([](auto& e){ e.verified["scope"]="cc:admin:read"; });
        reject([](auto& e){ e.verified["userId"]=e.pin.tenant; });
        reject([](auto& e){ e.verified["tenantId"]=e.pin.user; });
        reject([](auto& e){ e.verified["issuer"]="https://other.example"; });
        reject([](auto& e){ e.verified["projectKey"]="unregistered"; });
        reject([](auto& e){ e.verified["authEpoch"]=2; });
        reject([](auto& e){ e.verified["role"]="user"; });
        reject([](auto& e){ e.verified["membershipRole"]="admin"; });
        reject([](auto& e){ e.verified["mfaRevision"]=9; });
        reject([](auto& e){ e.verified["credentialGeneration"]=4; });
        reject([](auto& e){ e.verified["revocationGeneration"]="rev-3"; });
        reject([](auto& e){ e.pin.role="maintainer"; });
        reject([](auto& e){ e.session.login_id="other"; });
        reject([](auto& e){ e.cr_record.id.clear(); });
        reject([](auto& e){ e.cr_record.who.subject.user=e.pin.tenant; });
        reject([](auto& e){ e.requested.operation++; });
        reject([](auto& e){ e.requested.version++; });
        reject([](auto& e){ e.requested.recipient="other"; });
        reject([](auto& e){ e.requested.resource="other"; });
        reject([](auto& e){ e.requested.constraints="larger"; });
        reject([](auto& e){ e.approved.action="other"; });
        reject([](auto& e){ e.observed.service="other"; });
        reject([](auto& e){ e.observed.peer_key="other"; });
        reject([](auto& e){ e.observed.generation++; });
        reject([](auto& e){ e.consent_revision++; });
        reject([](auto& e){ e.consenter.user=e.pin.tenant; });
        reject([](auto& e){ e.consenter.tenant=e.pin.user; });
        reject([](auto& e){ e.consenter.issuer="https://other.example"; });
        reject([](auto& e){ e.consent.clear(); });
        reject([](auto& e){ e.consent_end=e.cr_record.expires-1; });
        reject([](auto& e){ e.now=e.cr_record.issued-1; });
        reject([](auto& e){ e.now=e.cr_record.expires; });
        reject([](auto& e){ e.surface=Surface::none; });
        const auto other=std::make_shared<ct::ConnectionState>();
        reject([&](auto& e){ e.receiver=other; });
        for (const auto& alt : rules) if (&alt!=&r)
            reject([&](auto& e){ e.requested.scope=alt.scope; e.requested.action=alt.action; });
        if (r.surface!=Surface::site) {
            reject([](auto& e){ e.owner.user=e.pin.tenant; });
            reject([](auto& e){ e.owner.tenant=e.pin.user; });
            reject([](auto& e){ e.owner.issuer="https://other.example"; });
        }
        if (r.surface==Surface::site) {
            reject([](auto& e){ e.site_oauth_and_filter=false; });
            reject([](auto& e){ e.oauth.client="other"; });
            reject([](auto& e){ e.oauth.origin+=".other.example"; });
            reject([](auto& e){ e.oauth.redirect+="?other"; });
            reject([](auto& e){ e.oauth.kind=e.registered.kind="artifact"; });
            reject([](auto& e){ e.oauth.client=e.registered.client="other"; });
            reject([](auto& e){ e.oauth.redirect=e.registered.redirect="https://other.example/auth-callback.html"; });
        }
        if (r.surface==Surface::nexus) reject([](auto& e){ e.nexus_route_allowed=false; });
        if (r.surface==Surface::human) reject([](auto& e){ e.human_screen=false; });
        if (r.once) reject([](auto& e){ e.step_up_for_intent=false; });
        auto over = orig;
        ++over.cr_record.expires;
        Admission long_grant(over.cr_record,f.link);
        CHECK(!long_grant.permits_nonmutating_intent(over) && !long_grant.try_reserve_change(over));
        auto last=orig;
        last.now=last.cr_record.expires-1;
        CHECK(a.permits_nonmutating_intent(last)==!r.once);
        CHECK(a.try_reserve_change(last)==r.once);
        CHECK(!a.try_reserve_change(last));
    }
    std::cout << "policy matrix " << checks << " PASS\n";
    Fixture read(rules[8]);
    const auto i = read.e.requested;
    for (auto s : {"operator:identity","*","resume","nexus:delegate","unknown",""}) {
        auto bad=i; bad.scope=s; bad_intent(bad);
    }
    { auto bad=i; bad.audience="cc"; bad_intent(bad); }
    { auto bad=i; bad.resource="*"; bad_intent(bad); }
    { auto bad=i; bad.constraints=""; bad_intent(bad); }
    { auto bad=i; bad.version=0; bad_intent(bad); }
    { auto bad=i; bad.operation=0; bad_intent(bad); }
    auto& e = read.e;
    Admission old(e.cr_record,read.link);
    CHECK(old.permits_nonmutating_intent(e));
    read.link.reset();
    CHECK(!read.ct_in.connection_open() && !old.permits_nonmutating_intent(e));
    read.link=std::make_shared<ct::ConnectionState>();
    e.receiver=read.link;
    CHECK(!old.permits_nonmutating_intent(e));
    ++e.observed.generation;
    e.cr_record.channel=e.observed;
    e.cr_record.id="reference-2";
    Admission rebound(e.cr_record,read.link);
    CHECK(rebound.permits_nonmutating_intent(e) && !old.permits_nonmutating_intent(e));
    ct::Caller caller;
    caller.authorize=[&](ct::SubjectUse){ return rebound.permits_nonmutating_intent(e); };
    CHECK(caller.authorize(ct::SubjectUse::Execute) && caller.authorize(ct::SubjectUse::Queue));
    e.grant_active=false;
    CHECK(!caller.authorize(ct::SubjectUse::Produce));
    CHECK(!caller.authorize(ct::SubjectUse::WriteResponse));
    CHECK(!caller.authorize(ct::SubjectUse::WritePush));
    // A currently valid new principal with a different auth generation cannot
    // inherit the previous grant, even if login and verify agree.
    e.grant_active=true;
    e.verified["authEpoch"]=e.login["authEpoch"]=4;
    CHECK(!rebound.permits_nonmutating_intent(e));
    Fixture expires(rules[8]);
    auto& v=expires.e;
    v.login["expiresAt"]=v.verified["expiresAt"]=1059;
    v.session.session_end=v.cr_record.who.session_end=1059;
    Admission extends_session(v.cr_record,expires.link);
    CHECK(!extends_session.permits_nonmutating_intent(v));
    Fixture personal(rules[0]);
    auto& x=personal.e;
    x.pin.kind="personal"; x.pin.tenant=x.pin.user; x.pin.role.clear();
    x.owner.kind="personal"; x.owner.tenant=x.pin.user;
    x.session.subject=x.consenter=x.owner;
    x.session.membership.clear();
    x.login["tenantKind"]="personal"; x.login["tenantId"]=x.pin.user;
    x.login["membershipRole"]=nullptr; x.verified=x.login;
    x.cr_record.who=x.session;
    Admission single(x.cr_record,personal.link);
    CHECK(single.permits_nonmutating_intent(x));
    x.pin.tenant="22222222-2222-4222-8222-222222222222";
    x.verified["tenantId"]=x.login["tenantId"]=x.pin.tenant;
    CHECK(!single.permits_nonmutating_intent(x));
    Fixture d(rules[9]);
    Admission change(d.e.cr_record,d.link);
    std::atomic_int winners{};
    std::barrier start(16);
    {
        std::vector<std::jthread> threads;
        for(int j=0;j<16;++j) threads.emplace_back([&]{
            start.arrive_and_wait();
            if(change.try_reserve_change(d.e)) ++winners;
        });
    }
    CHECK(winners==1 && !change.try_reserve_change(d.e));
    std::cout << "reconnect + single reservation " << winners << "/16 PASS\n"
              << "total " << checks << " PASS\n";
}
