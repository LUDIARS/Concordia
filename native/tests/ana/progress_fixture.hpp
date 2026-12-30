#pragma once
#include "ana/surface/progress.hpp"
#include <stdexcept>
namespace concordia::ana::progress {
inline Row event(const Identity& a,int seq,Row payload) {
	return {{"type",a.type},{"version",1},{"workerId",a.worker},{"runId",a.run},{"chain",a.chain},
		{"sequence",seq},{"observedAt",54+seq},{"payload",payload}};
}
inline Row sample(int frame) {
	Row list=Row::array();
	for (const auto& task:{"owner","delegated","held","review"}) {
		const std::string id=task;
		const bool review=id=="review";
		const std::string head=review?std::string(40,'a'):"";
		Identity a{"sandbox",id=="delegated"?"child-b":"child-a","run-"+id,review?"revisor.review":"actio.task","chain-"+id,id,head,1};
		Projection p{a};
		auto add=[&](int seq,Row change) {
			if (p.ingest(a,event(a,seq,change),60)!=Change::applied) throw std::runtime_error("invalid fixture");
		};
		if (review) {
			auto tests=Row::array({
				Row{{"name","structure"},{"state","passed"},{"progress",100},{"reason",""},{"evidence","artifact-1"}},
				Row{{"name","integration"},{"state","running"},{"progress",35},{"reason",""},{"evidence","artifact-2"}},
				Row{{"name","stress"},{"state","unrun"},{"progress",0},{"reason",""},{"evidence","pending"}}});
			add(1,{{"review",id},{"head",head},{"score",80},{"scale","0-100"},{"method","fixture-v1"},{"tests",tests}});
			if (frame==1) {
				tests.at(1).update(Row{{"state","failed"},{"progress",65},{"reason","schema-mismatch"},{"evidence","artifact-3"}});
				add(2,{{"tests",tests}});
			}
		} else {
			add(1,{{"task",id},{"state",id=="owner"?"decision":id},{"progress",id=="delegated"?50:0},
				{"runnable",id!="held"},{"stalled",id=="held"},{"ref","ref-"+id}});
		}
		list.push_back(p.view());
	}
	return list;
}
}
