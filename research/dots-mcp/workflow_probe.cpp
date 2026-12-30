// Synthetic, single-threaded. Authentication is supplied by the test, never by file fields.
#include "ana/engine_bench.hpp"
#include <cassert>
#include <iostream>
using namespace concordia::ana;
using namespace concordia::ana::test;
using namespace std::string_literals;

namespace {
void require(bool b) { if (!b) throw std::invalid_argument("denied"); }
template<class F> void denied(F f) {
    try { f(); } catch (const std::invalid_argument&) { return; }
    assert(false);
}
const std::string game="game-testing/ingenium-autoplay", personal="personal/receipt-total-line", foundation="foundation/revisor-test-review";
Json file_json(const std::string& bytes) {
    require(bytes.size()<=4096);
    std::set<std::pair<int,std::string>> keys;
    auto j=Json::parse(bytes,[&](int depth,Json::parse_event_t e,Json& val){
        require(depth<=2 && e!=Json::parse_event_t::array_start);
        if(e==Json::parse_event_t::key) require(keys.emplace(depth,val.get<std::string>()).second);
        return true;
    },false);
    require(j.is_object() && j.size()==4 && j.contains("schema") && j["schema"].is_number_unsigned()
        && j["schema"]==1 && j.contains("rev") && j["rev"].is_number_unsigned() && j["rev"]>0
        && j.contains("workflow") && j["workflow"].is_string() && j.contains("inputs") && j["inputs"].is_object());
    return j;
}
Json inert(const std::string& name) {
    auto j=fixture("surface-flow-approve");
    j["flow"]=name;
    j["summary"]="Synthetic human decision only";
    if(name=="ingenium-autoplay")
        j["inputs"]=Json::parse(R"({"game-id":{"type":"id","required":true},"purpose":{"type":"enum","values":["inspect","smoke"],"required":true}})");
    return j;
}
struct Actor { std::string person,session,project,scope; bool verified=true; };
struct Ticket { Json file; std::string digest,person,session,project; int64_t expiry; };
struct Lab {
    Bench b{inert("receipt-total-line")};
    std::map<std::string,FlowDefinition> registry;
    void add(const std::string& path,const Json& raw) {
        auto split=path.find('/');
        require(split!=path.npos && is_name(path.substr(0,split)) && is_name(path.substr(split+1)));
        auto f=parse_flow(raw);
        if(!f) throw std::runtime_error(f.error().text());
        require(f && f->by_person && check_flow(*f,[](auto)->const Action*{return nullptr;}).empty());
        require(!registry.contains(path));
        for(auto& [_,v]:registry) require(v.flow!=f->flow);
        b.engine->add_flow(*f);
        registry.emplace(path,*f);
    }
    const FlowDefinition& match(const Actor& a,const Json& j) {
        const auto key=j.at("workflow").get<std::string>();
        require(a.verified && a.project=="p1" && !a.session.empty() && b.roles.contains(a.person+":operator")
            && a.scope==key && registry.contains(key));
        auto& f=registry.at(key);
        auto& in=j.at("inputs");
        require(j.at("rev")==f.rev && !check_values(f.inputs,in,"inputs")  );
        if(key==game) require(in.size()==2 && in.at("game-id")=="demo" && in.at("purpose")=="smoke");
        else require(in.size()==1 && in.contains("build") && is_name(in.at("build").get<std::string>()));
        return f;
    }
    Ticket validate(const Actor& a,const std::string& text) {
        const auto j=file_json(text);
        return {j,match(a,j).digest,a.person,a.session,a.project,b.clock+30000};
    }
    Started start(const Actor& a,const Ticket& t,const std::string& key,bool explicit_start) {
        auto& f=match(a,t.file);
        require(explicit_start && t.digest==f.digest && t.expiry>b.clock && t.session==a.session &&
            t.person==a.person && t.project==a.project && is_id(key));
        StartRequest r;
        r.person={a.person,a.verified}; r.flow=f.flow; r.project=a.project; r.start_key=key;
        r.inputs=t.file.at("inputs"); r.entity=r.inputs.at(a.scope==game?"game-id":"build").get<std::string>(); r.title="Synthetic decision";
        auto started=b.engine->start(r);
        require(started && started->run.requester==a.person && started->run.flow_rev==f.rev && started->run.flow_digest==f.digest);
        return *started;
    }
};
std::string read_example(const char* literal) {
    std::ifstream in(literal);
    assert(in);
    return {std::istreambuf_iterator<char>(in),{}};
}
}
int main() {
    Lab l;
    auto a=inert("receipt-total-line"), b=inert("revisor-test-review");
    l.add(personal,a);
    l.add(foundation,b);
    l.add(game,inert("ingenium-autoplay"));
    denied([&]{l.add(personal,b);});
    denied([&]{l.add("qa/receipt-total-line",a);});
    l.add("qa/receipt-total-line",inert("qa-receipt"));
    assert(l.registry.at(personal).flow!=l.registry.at("qa/receipt-total-line").flow);
    const auto p=read_example("examples/personal.json"),q=read_example("examples/foundation.json");
    Actor first{"mika","local","p1",personal},second{"ren","cloud","p1",foundation};
    l.b.roles.insert("ren:operator");
    denied([&]{l.validate(first,q);}); denied([&]{l.validate(second,p);});
    auto t=l.validate(first,p);
    for(auto name:{"personal","personal/*","../receipt-total-line","personal/%2e%2e","personal//receipt-total-line","personal/../receipt-total-line","https://invalid"}){
        auto j=t.file;j["workflow"]=name;auto x=first;x.scope=name;
        denied([&]{l.validate(x,j.dump());});
    }
    for(auto bytes:{""s,p+p,p+std::string(4097,' '),"{\"rev\":1,"+p.substr(1),"{\"url\":\"x\","+p.substr(1),
            "{\"command\":\"x\","+p.substr(1),"{\"path\":\"x\","+p.substr(1)})
        denied([&]{l.validate(first,bytes);});
    for(auto in:{Json{{"build","../b7"}},Json{{"build","https://x"}},Json{{"build",1}},Json{{"build","b7"},{"argv","x"}},Json::array(),Json::object()}){
        auto j=t.file;j["inputs"]=in;denied([&]{l.validate(first,j.dump());});
    }
    auto j=t.file;j["rev"]=2; denied([&]{l.validate(first,j.dump());});
    denied([&]{l.start(first,t,"s1",false);});
    auto x=first;x.session="other";denied([&]{l.start(x,t,"s1",true);});
    x=first;x.verified=false;denied([&]{l.start(x,t,"s1",true);});
    l.b.roles.erase("mika:operator");denied([&]{l.start(first,t,"s1",true);});l.b.roles.insert("mika:operator");
    auto original=l.registry.at(personal);
    l.registry.at(personal).digest="changed";denied([&]{l.start(first,t,"s1",true);});
    l.registry.at(personal)=original;
    l.b.clock+=30001;denied([&]{l.start(first,t,"s1",true);});
    assert(l.b.open_decisions().empty());
    std::cout<<"PASS strict import, distinct groups, duplicate names, revoked, stale, ACL, explicit start only\n";
    Actor third{"mika","game","p1",game};
    const auto g=read_example("examples/game.json");
    denied([&]{l.validate(first,g);});
    auto bad=file_json(g);bad["inputs"]["purpose"]="inspect";
    denied([&]{l.validate(third,bad.dump());});
    for(auto& actor:{first,second,third}) {
        auto ticket=l.validate(actor,actor.scope==personal?p:actor.scope==foundation?q:g);
        auto key=actor.scope==personal?"s1":actor.scope==foundation?"s2":"s3";
        auto s=l.start(actor,ticket,key,true);
        auto id=s.run.id;
        assert(!s.existing && !id.empty() && (s.run.status==RunStatus::running||s.run.status==RunStatus::waiting_person));
        auto again=l.start(actor,ticket,key,true);
        assert(again.existing && again.run.id==id);
        auto changed=ticket.file;changed["inputs"]["build"]="b9";
        denied([&]{l.start(actor,l.validate(actor,changed.dump()),key,true);});
        l.b.drive();
        assert(l.b.run(id).status==RunStatus::waiting_person && l.b.open_decisions().size()==1);
        l.b.reply(actor.scope==foundation?DecisionChoice::deny:DecisionChoice::allow);
        l.b.drive();
        auto end=l.b.run(id).status;
        assert(end==(actor.scope==foundation?RunStatus::cancelled:RunStatus::completed));
        assert(l.start(actor,ticket,key,true).run.status==end);
        std::cout<<"PASS "<<actor.scope<<" receipt="<<key<<" run="<<id<<" projection=pending raw="<<name_of(s.run.status)
            <<" -> waiting_person -> "<<name_of(end)<<" (replay same id, changed inputs refused)\n";
    }
}
