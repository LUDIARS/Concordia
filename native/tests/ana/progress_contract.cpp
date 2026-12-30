#include "progress_fixture.hpp"
#include <iostream>
using namespace concordia::ana::progress;
int main() {
	int n=0;
	auto check=[&](bool pass) {if (!pass) throw std::runtime_error(std::to_string(n+1)); ++n;};
	auto first=sample(0),next=sample(1);
	check(first.at(3).at("payload").at("tests").at(1).at("state")=="running");
	check(next.at(3).at("payload").at("tests").at(1).at("state")=="failed");
	Identity a{"sandbox","child-a","run-owner","actio.task","chain-owner","owner","",1};
	Projection p{a};
	auto data=first.at(0).at("payload");
	auto start=event(a,1,data);
	for (auto k:{"version","chain","workerId","runId","type","observedAt","sequence"}) {
		auto bad=start;bad[k]="wrong";
		check(p.ingest(a,bad,60)==Change::invalid);
	}
	for (auto k:{&Identity::tenant,&Identity::worker,&Identity::run,&Identity::chain,&Identity::resource}) {
		auto other=a;other.*k="wrong";
		check(p.ingest(other,start,60)==Change::invalid);
	}
	check(p.ingest(a,start,60)==Change::applied);
	check(p.ingest(a,start,60)==Change::stale);
	check(p.ingest(a,event(a,2,{{"progress","12"}}),60)==Change::invalid);
	check(p.ingest(a,event(a,2,{{"task","other"}}),60)==Change::invalid);
	check(p.ingest(a,event(a,3,{{"progress",15}}),60)==Change::gap);
	check(p.ingest(a,event(a,2,{{"progress",12}}),60)==Change::gap && p.sequence==1);
	check(p.ingest(a,event(a,3,data),60,true)==Change::applied && !p.gap);
	check(p.ingest(a,event(a,4,{{"progress",22}}),60)==Change::applied && p.payload["progress"]==22);
	check(p.ingest(a,event(a,2,data),60,true)==Change::stale);
	a={"sandbox","child-a","run-review","revisor.review","chain-review","review",std::string(40,'a'),1};
	Projection v{a};
	data=first.at(3).at("payload");
	check(v.ingest(a,event(a,1,data),60)==Change::applied);
	for (auto k:{"score","head","method","scale","review","tests"}) check(v.ingest(a,event(a,2,{{k,false}}),60)==Change::invalid);
	check(v.ingest(a,event(a,2,{{"head",std::string(40,'b')}}),60)==Change::invalid);
	std::cout<<n<<" projection checks OK\n";
}
