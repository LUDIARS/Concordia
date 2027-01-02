// Domain: web-access. Isolated signed fixture only. No real issuer, user or worker.
#include "web_sso/consent_proof.hpp"
#include "web_sso/consent_ledger.hpp"
#include "testkit/pair.hpp"
#include <barrier>
#include <thread>
#include <iostream>
namespace ct=celeritas;
namespace kt=celeritas::test;
namespace ps=cr::core::paseto;
using namespace concordia::web_sso::consented;
using namespace std::chrono_literals;
static int checks{};
#define EXPECT(...) do{ if(!(__VA_ARGS__))throw std::runtime_error("line "+std::to_string(__LINE__)); ++checks; }while(false)

struct Fixture {
    std::string seed=lapilli::crypto::random_hex(16);
    SignedAdapter verifier{"test-only",ps::ed25519_public_from_seed(seed)};
    std::shared_ptr<ct::ConnectionState> link=std::make_shared<ct::ConnectionState>();
    Context e{};
    I now=cr::core::now_ms();
    Fixture(){
        auto sec=now/1000;
        e.now_ms=now;
        e.pin={"https://issuer.invalid","11111111-1111-4111-8111-111111111111","cc-test",
               "organization","22222222-2222-4222-8222-222222222222","owner"};
        auto& p=e.pin;
        e.owner={p.issuer,p.user,p.kind,p.tenant};
        e.login={{"issuer",p.issuer},{"userId",p.user},{"projectKey",p.project},{"role","admin"},
            {"tenantKind",p.kind},{"tenantId",p.tenant},{"membershipRole",p.role},
            {"scope","operator:identity"},{"authTime",sec-60},{"authExpiresAt",sec+1200},{"expiresAt",sec+900},
            {"authEpoch",1},{"mfaRevision",2},{"credentialGeneration",3},{"revocationGeneration","rev1"}};
        e.current=e.login;
        e.actor="actor";e.recipient="beta";e.peer="alpha";e.key=kt::key_of("alpha");
        e.binding={{"generation",1},{"senderId","sender-a"},{"connectionId","socket-1"}};
        e.verified_sender=e.online=e.approved=e.enabled=e.route_permitted=e.open=true;
        e.bound=e.observed=link;
        e.operation=kt::kWork;e.version=1;e.scope="nexus:delegate";
        e.consent={{"consentId","consent-1"},{"revision",1},{"issuer",p.issuer},{"userId",p.user},
            {"tenantKind",p.kind},{"tenantId",p.tenant},{"membershipRole",p.role},{"projectKey",p.project},
            {"recipient",e.recipient},{"actor",e.actor},{"service",e.peer},{"peerKey",e.key},
            {"route",{{"site","site"},{"runner","runner"},{"provider","local"},{"profile","offline"},
              {"model","none"},{"project","synthetic"},{"contract","contract-v1"}}},
            {"scopes",{"nexus:connect","nexus:read","nexus:delegate"}},{"dataClass","synthetic"},
            {"currency","JPY"},{"maxMicros",100},{"maxUses",2},{"expiresAt",sec+600}};
        select("first",60);
    }
    void select(std::string id,I reserve){
        e.request={{"requestId",id},{"scope",e.scope},{"operation",e.operation},{"version",1},
           {"task","task"},{"run","run"},{"attempt",id},{"resource","fixed-version"},{"limitMicros",reserve}};
    }
    Json claims()const {
        return {{"typ","cc.business.v2"},{"iss",e.pin.issuer},{"sub",e.pin.user},{"aud",e.recipient},
            {"jti","jti-"+e.request.at("requestId").get<std::string>()},
            {"iat",cr::core::to_iso8601(now)},{"exp",cr::core::to_iso8601(now+30000)},
            {"consent",e.consent},{"binding",e.binding},{"intent",e.request},
            {"authEpoch",1},{"mfaRevision",2},{"credentialGeneration",3},{"revocationGeneration","rev1"},
            {"authExpiresAt",e.current.at("authExpiresAt")}};
    }
    std::string sign(const Json& v){return ps::sign_claims(v,seed,"test-only");}
    Operation op(){return verifier.check(sign(claims()),e).value();}
};

static void contract() {
    Fixture f;
    auto p=f.claims(); auto& e=f.e;
    const auto proof=f.sign(p);
    EXPECT(f.verifier.check(proof,e));
    auto invalid=proof; invalid[35]=invalid[35]=='a'?'b':'a';
    EXPECT(!f.verifier.check(invalid,e));
    EXPECT(!SignedAdapter("test-only",ps::ed25519_public_from_seed(lapilli::crypto::random_hex(16))).check(proof,e));
    EXPECT(!f.verifier.check(ps::sign_claims(p,f.seed,"other"),e));
    EXPECT(!f.verifier.check("resume-only",e));
    for(auto k:{"typ","iss","sub","aud","jti","exp","iat","consent","intent","binding","authEpoch",
                "mfaRevision","credentialGeneration","revocationGeneration","authExpiresAt"}){
        auto s=p;s.erase(k);EXPECT(!f.verifier.check(f.sign(s),e));
    }
    for(auto k:{"issuer","userId","tenantKind","tenantId","membershipRole","recipient","actor","service","peerKey",
                "dataClass","currency","maxMicros","maxUses","revision","expiresAt","scopes"}){
        auto s=p;s["consent"][k]="other"; EXPECT(!f.verifier.check(f.sign(s),e));
    }
    for(auto k:{"site","runner","provider","profile","model","project","contract"}){
        auto s=p;s["consent"]["route"][k]="other"; EXPECT(!f.verifier.check(f.sign(s),e));
    }
    for(auto k:{"scope","operation","version","requestId","resource","run","task","attempt","limitMicros"}){
        auto s=p;s["intent"][k]="other";EXPECT(!f.verifier.check(f.sign(s),e));
    }
    for(auto k:{"senderId","generation","connectionId"}){
        auto s=p;s["binding"][k]="other"; EXPECT(!f.verifier.check(f.sign(s),e));
    }
    for(auto k:{"operator:identity","cc:admin","cc:join:approve","cc:deploy","keys:write","service:stop","public:write","*"}){
        auto x=e;x.request["scope"]=x.scope=k;x.consent["scopes"]={k};
        auto s=p;s["intent"]=x.request;s["consent"]=x.consent;
        EXPECT(!f.verifier.check(f.sign(s),x));
    }
    auto bad=p;bad["typ"]="operator:identity";EXPECT(!f.verifier.check(f.sign(bad),e));
    bad=p;bad["exp"]=cr::core::to_iso8601(f.now+30001);EXPECT(!f.verifier.check(f.sign(bad),e));
    bad=p;bad["iat"]=cr::core::to_iso8601(f.now+100);EXPECT(!f.verifier.check(f.sign(bad),e));
    auto op=f.op();auto x=e;
    x.now_ms=f.now+29999;EXPECT(op.permits(x));x.now_ms++;EXPECT(!op.permits(x));
    for(auto member:{&Context::verified_sender,&Context::online,&Context::approved,&Context::enabled,
                     &Context::route_permitted,&Context::open}){
        x=e;x.*member=false;EXPECT(!op.permits(x));
    }
    x=e;x.owner.user=x.owner.tenant;EXPECT(!op.permits(x));
    x=e;x.owner.tenant=x.owner.user;EXPECT(!op.permits(x));
    auto replaced=std::make_shared<ct::ConnectionState>();
    x=e;x.observed=x.bound=replaced;EXPECT(!op.permits(x));
    x=e;x.current["authEpoch"]=8;EXPECT(!op.permits(x));
    x=e;x.current["membershipRole"]="admin";EXPECT(!op.permits(x));
    for(auto scope:{"nexus:read","nexus:connect"}){
        e.request["scope"]=e.scope=scope;e.request["limitMicros"]=0;
        e.request["task"]=e.request["run"]=e.request["attempt"]=nullptr;
        EXPECT(f.verifier.check(f.sign(f.claims()),e));
    }
    Fixture altered;
    altered.e.request["limitMicros"]=101;
    EXPECT(!altered.verifier.check(altered.sign(altered.claims()),altered.e));
    altered.e.request["limitMicros"]=1.0;
    EXPECT(!altered.verifier.check(altered.sign(altered.claims()),altered.e));
    auto fractional=altered.claims();fractional["kid"]="test-only";
    altered.e.request["limitMicros"]=1;
    EXPECT(!altered.verifier.check(ps::sign_v4_public(fractional.dump(),altered.seed),altered.e));
    altered.e.consent["scopes"]={"nexus:read"};
    EXPECT(!altered.verifier.check(altered.sign(altered.claims()),altered.e));
    altered.e.consent["scopes"]={"nexus:delegate","nexus:delegate"};
    EXPECT(!altered.verifier.check(altered.sign(altered.claims()),altered.e));
    altered.e.consent["scopes"]={"nexus:delegate"};
    altered.e.consent["expiresAt"]=altered.now/1000+29;
    EXPECT(!altered.verifier.check(altered.sign(altered.claims()),altered.e));
    std::cout<<"signature/subject/intent "<<checks<<" PASS"<<std::endl;
}
static void persistence() {
    Fixture f;
    auto live=[&]{return f.e;};
    auto first=f.op();auto usage=[](I n,I a){return std::pair<I,I>{n,a};};
    {
        Ledger db("budget.db",true);
        EXPECT(db.reserve(first,live));EXPECT(!db.reserve(first,live));
        EXPECT(db.dispatch(first,live));EXPECT(!db.abort_unsent("first"));
        EXPECT(db.usage("consent-1")==usage(1,60));
    }
    Ledger db("budget.db");
    EXPECT(!db.reserve(first,live) && !db.dispatch(first,live));
    EXPECT(db.usage("consent-1")==usage(1,60));
    auto status=db.status("consent-1","first");
    EXPECT(status && status->phase==Ledger::Phase::inflight && !status->actual && status->held==60);
    EXPECT(!db.status("other","first"));
    f.select("over",41);EXPECT(!db.reserve(f.op(),live));
    EXPECT(!db.settle("first",-1,"zero") && !db.settle("first",61,"over"));
    EXPECT(db.settle("first",25,"receipt1") && db.settle("first",25,"receipt1"));
    EXPECT(!db.settle("first",26,"receipt1") && !db.settle("first",25,"other"));
    EXPECT(db.usage("consent-1")==usage(1,25));
    EXPECT(db.status("consent-1","first")->actual==25);
    f.select("duplicate",1);f.e.request["attempt"]="first";EXPECT(!db.reserve(f.op(),live));
    f.select("cancel",75);auto cancel=f.op();
    EXPECT(db.reserve(cancel,live));f.e.online=false;EXPECT(!db.dispatch(cancel,live));f.e.online=true;
    EXPECT(db.abort_unsent("cancel"));EXPECT(!db.abort_unsent("cancel") && !db.reserve(cancel,live));
    EXPECT(db.usage("consent-1")==usage(1,25));
    f.select("final",75);
    auto final=f.op(); int calls=0;
    EXPECT(!db.reserve(final,[&]{auto x=f.e;x.enabled=++calls==1;return x;}));
    EXPECT(db.usage("consent-1")==usage(1,25));
    EXPECT(db.reserve(final,live) && db.dispatch(final,live));
    EXPECT(!db.settle("final",50,"receipt1"));EXPECT(db.settle("final",50,"receipt2"));
    f.select("one-more",0);EXPECT(!db.reserve(f.op(),live));EXPECT(db.usage("consent-1")==usage(2,75));
    f.e.consent["maxUses"]=10;
    EXPECT(!db.reserve(f.op(),live));  // consent ID cannot be relabelled for more uses
    f.e.consent["maxUses"]=2;
    Ledger read("read.db",true);
    Fixture ro;
    ro.e.request["scope"]=ro.e.scope="nexus:read";ro.e.request["limitMicros"]=0;
    ro.e.request["task"]=ro.e.request["run"]=ro.e.request["attempt"]=nullptr;
    auto op=ro.op();auto get=[&]{return ro.e;};
    EXPECT(read.reserve(op,get) && read.dispatch(op,get) && !read.reserve(op,get));
    EXPECT(read.usage("consent-1")==usage(0,0) && read.settle("first",0,"read-result"));
    Ledger fenced("generation.db",true);
    Fixture gen;
    auto old=gen.op();auto old_ctx=gen.e;
    EXPECT(fenced.reserve(old,[&]{return old_ctx;}));
    gen.e.binding["generation"]=2;
    gen.e.binding["connectionId"]="new-socket";
    gen.select("new",40);
    EXPECT(fenced.reserve(gen.op(),[&]{return gen.e;}));
    EXPECT(!fenced.dispatch(old,[&]{return old_ctx;}));
    EXPECT(fenced.abort_unsent("first") && fenced.usage("consent-1")==usage(1,40));
    Ledger raced("race.db",true);
    std::atomic_int winners{};std::barrier barrier(8);
    {
        std::vector<std::jthread> threads;
        for(int j=0;j<8;++j)threads.emplace_back([&,j]{
            Fixture copy=f;copy.select("race-"+std::to_string(j),60);
            auto op=copy.op(); Ledger local("race.db");
            barrier.arrive_and_wait();
            if(local.reserve(op,[&]{return copy.e;}))++winners;
        });
    }
    EXPECT(winners==1 && raced.usage("consent-1")==usage(1,60));
    EXPECT(raced.revoke("consent-1"));
    EXPECT(!raced.reserve(f.op(),live));
    Ledger cold("cold.db",true);
    EXPECT(cold.revoke("consent-1") && !cold.reserve(f.op(),live));
    std::cout<<"sqlite reopen/settle/refund/revoke and budget race "<<winners<<"/8 PASS"<<std::endl;
}
static void transport();
int main(int argc,char** argv){
    try {
        if(argc==2 && std::string_view(argv[1])=="stage-interruption"){
            Fixture f;
            Ledger db("interrupted.db",true);
            auto current=[&]{return f.e;};
            auto sent=f.op();
            EXPECT(db.reserve(sent,current) && db.dispatch(sent,current));
            f.select("unsent",40);
            EXPECT(db.reserve(f.op(),current));
            std::_Exit(27); // No C++ destructors or graceful SQLite close.
        }
        if(argc==2 && std::string_view(argv[1])=="reconcile"){
            Ledger db("interrupted.db");
            EXPECT(db.usage("consent-1")==std::pair<I,I>{2,100});
            EXPECT(db.status("consent-1","first")->phase==Ledger::Phase::inflight);
            EXPECT(!db.abort_unsent("first"));
            EXPECT(db.status("consent-1","unsent")->phase==Ledger::Phase::reserved);
            EXPECT(db.abort_unsent("unsent") && !db.abort_unsent("unsent"));
            EXPECT(db.usage("consent-1")==std::pair<I,I>{1,60});
            EXPECT(db.settle("first",32,"receipt-after-restart"));
            EXPECT(db.settle("first",32,"receipt-after-restart"));
            EXPECT(!db.settle("first",33,"receipt-after-restart"));
            EXPECT(db.usage("consent-1")==std::pair<I,I>{1,32});
            EXPECT(db.status("consent-1","first")->actual==32);
            std::cout<<"RESTART "<<checks<<" PASS"<<std::endl;
            return 0;
        }
        contract();persistence();transport();std::cout<<"TOTAL "<<checks<<" PASS\n";}
    catch(const std::runtime_error& e){
        if(std::string_view(e.what()).starts_with("line "))std::cerr<<e.what();
        std::cerr<<" failure after "<<checks<<" checks\n";return 1;
    }catch(...){std::cerr<<"failure after "<<checks<<" checks\n";return 1;}
}
static void transport(){
    Ledger db("wss.db",true);
    Fixture f;
    std::mutex mutex;
    std::weak_ptr<const ct::ConnectionState> handshake,active;
    std::optional<Operation> saved;
    std::string ref;
    std::atomic_int delivered{};
    std::atomic_bool cut_after_queue{};
    auto live=[&]{
        std::lock_guard hold(mutex);
        auto e=f.e;
        auto link=active.lock();
        e.observed=link;e.open=link && link->open();
        e.now_ms=std::max(e.now_ms,cr::core::now_ms());
        return e;
    };
    auto lookup=[&](const std::string& id)->std::optional<Operation>{
        std::lock_guard hold(mutex);
        if(id.empty() || id!=ref)return {};
        return saved;
    };
    kt::Pair pair;
    pair.provider.on(kt::kWork,[&](ct::Request&& req,ct::Reply reply){
        auto op=lookup(req.caller.subject.value_or(""));
        // Task input is the immutable registered synthetic version. No payload substitution.
        if(op && kt::cbor(req.params)==kt::cbor(portus::Json::object()) &&
           db.reserve(*op,live) && db.dispatch(*op,live)){
            ++delivered;
            if(cut_after_queue.exchange(false)){
                std::lock_guard lock(mutex);
                f.e.enabled=false;
            }
            reply.finish(kt::cbor(portus::Json::object()));
        } else reply.refuse({.code=kt::kErrors.unauthenticated,.message="denied"});
    });
    pair.provider.options.operations.back().requires_subject=true;
    auto& verify=pair.provider.options.verify;
    verify=[&,base=verify](const ct::Credentials& c)->std::optional<ct::Caller>{
        if(!base(c)||!c.connection_open()||c.connected_service!="alpha"||c.route!=ct::Route::Remote)return {};
        // Test-only empty echo establishes the receiver-local mTLS socket reference.
        if(c.operation==kt::kEcho && c.subject_auth.empty()){
            std::lock_guard hold(mutex);
            handshake=c.connection;return base(c);
        }
        if(c.operation!=kt::kWork || c.contract_version!=1)return {};
        auto op=lookup(c.subject_auth);
        if(!op)return {};
        auto allows=[&,c](ct::SubjectUse){
            auto current=lookup(c.subject_auth);
            if(!current||!c.connection_open())return false;
            auto e=live();
            e.observed=c.connection;
            e.peer=c.connected_service;e.key=c.connected_key;
            e.operation=c.operation;e.version=c.contract_version;
            return current->permits(e);
        };
        if(!allows(ct::SubjectUse::Execute))return {};
        return ct::Caller{c.connected_service,c.subject_auth,allows,
            std::chrono::steady_clock::now()+std::chrono::milliseconds(op->expiry()-cr::core::now_ms())};
    };
    pair.open(ct::Route::Remote);
    auto peer=pair.peer();
    kt::Station sibling("alpha");sibling.options.local=false;
    sibling.node=ct::Node::start(sibling.options).node;
    EXPECT(sibling.node!=nullptr);
    auto other=sibling.to(pair.provider);
    const auto bind=[&](ct::Peer& p,int generation){
        EXPECT(p.call(kt::outgoing(kt::kEcho),3s).body.has_value());
        std::lock_guard hold(mutex);
        EXPECT(!handshake.expired() && handshake.lock()!=active.lock());
        active=handshake;
        f.e.bound=f.e.observed=active;
        f.e.binding["connectionId"]="socket-"+std::to_string(generation);
        f.e.binding["generation"]=generation;
    };
    const auto issue=[&](std::string name,I cost){
        std::lock_guard hold(mutex);
        f.select(name,cost);
        saved=f.op();
        ref=lapilli::crypto::random_hex(16);
        return ref;
    };
    const auto send=[](ct::Peer& p,const std::string& reference){
        return bool(p.call(kt::outgoing(kt::kWork,portus::Json::object(),reference),3s).body);
    };
    bind(peer,1);
    auto first=issue("req1",60);
    EXPECT(!send(peer,"") && !send(peer,"operator:identity") && !send(peer,"resume-ticket"));
    EXPECT(!send(other,first));
    {std::lock_guard hold(mutex); f.e.owner.user=f.e.owner.tenant;}
    EXPECT(!send(peer,first));
    {std::lock_guard hold(mutex); f.e.owner.user=f.e.pin.user;f.e.online=false;}
    EXPECT(!send(peer,first));
    {std::lock_guard hold(mutex); f.e.online=true;f.e.now_ms=f.now+30000;}
    EXPECT(!send(peer,first));
    {std::lock_guard hold(mutex); f.e.now_ms=f.now; f.e.verified_sender=false;}
    EXPECT(!send(peer,first) && delivered==0);
    {std::lock_guard hold(mutex); f.e.verified_sender=true;}
    EXPECT(send(peer,first) && delivered==1);
    EXPECT(!send(peer,first) && delivered==1);
    EXPECT(db.settle("req1",40,"receipt-1"));
    std::cout<<"real mTLS WSS owner/expiry/sender/offline/replay PASS"<<std::endl;
    pair.caller.close();
    bind(other,2);
    EXPECT(!send(other,first));
    EXPECT(!send(other,issue("req-over",61)) && delivered==1);
    const auto next=issue("req2",60);
    cut_after_queue=true;
    EXPECT(!send(other,next) && delivered==2);
    EXPECT(!send(other,next));
    EXPECT(db.revoke("consent-1"));
    EXPECT(db.usage("consent-1")==std::pair<I,I>{2,100});
    EXPECT(db.settle("req2",50,"receipt-2"));
    EXPECT(db.usage("consent-1")==std::pair<I,I>{2,90});
    EXPECT(pair.provider.log_text().find(first)==std::string::npos &&
           pair.provider.log_text().find(next)==std::string::npos);
    std::cout<<"WSS rebind, no quota reset, revoked response suppressed, settlement PASS"<<std::endl;
    sibling.close();pair.provider.close();
}
