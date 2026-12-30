// Domain: ana-engine
// 必須検査の判定: 決まりと証跡の組が 1 つでも合わなければ、合格と言わない。
#include "ana/workflows/required_gate.hpp"
#include "ana/fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana::workflows::required;

LAPILLI_TEST("a pass needs every required check with its own evidence") {
	const Row policy=concordia::ana::test::fixture("gates/implementation");
	const std::string hash(64,'a'),head(40,'b'),other(40,'c');
	const Ticket ticket{"scope",hash,"key",1,{{"head",head}}};
	Row tests=Row::array(),proofs=Row::object();
	for (const auto& check:policy["checks"]) {
		const auto name=check.at("id").get<std::string>();
		tests.push_back({{"name",name},{"state","passed"},{"progress",100},{"reason",""},{"evidence",name}});
		proofs[name]={{"pin",hash},{"check",check},{"readable",true},{"state","passed"},{"digest",hash}};
	}
	Row report={{"pin",hash},{"proofs",proofs},{"result",{{"review","id"},{"head",head},{"score",0},{"scale","0-100"},{"method","v1"},{"tests",tests}}}};
	int checks=0;
	auto test=[&](const Row& p,const Row& r,const std::string& expected) {
		std::string result;
		try { result=evaluate(p,r,ticket); } catch(const std::exception&) {result="invalid";}
		if (result!=expected) throw lapilli::test::Failure(std::to_string(checks)+": "+result);
		++checks;
	};
	test(policy,report,"passed");
	auto bad=report;
	bad["result"]["score"]=100;
	test(policy,bad,"passed");
	bad["result"]["head"]=other;
	test(policy,bad,"invalid");
	bad=report;bad["pin"]="other";
	test(policy,bad,"invalid");
	bad=report;bad["result"]["tests"].erase(1);
	test(policy,bad,"unrun");
	bad=report;bad["result"]["tests"][1]=tests[0];
	test(policy,bad,"invalid");
	bad=report;bad["proofs"]=Row::object();
	test(policy,bad,"unrun");
	bad=report;bad["result"]["tests"][1]["state"]="running";
	test(policy,bad,"running");
	bad=report;bad["result"]["tests"][1].update(Row{{"state","failed"},{"reason","test-mismatch"}});
	test(policy,bad,"failed");
	bad=report;bad["result"]["tests"][1]["state"]="ci-passed";
	test(policy,bad,"invalid");
	for (const auto& [ref,_]:proofs.items()) {
		for (const auto key:{"pin","state","readable","digest","check"}) {
			bad=report;bad["proofs"][ref][key]=false;
			test(policy,bad,"invalid");
		}
		for (const auto key:{"id","target","kind","capability"}) {
			bad=report;bad["proofs"][ref]["check"][key]="wrong";
			test(policy,bad,"invalid");
		}
	}
	auto changed=policy;
	changed["checks"][1]=changed["checks"][0];
	test(changed,report,"invalid");
	LAPILLI_CHECK_EQ(checks,29);
}
