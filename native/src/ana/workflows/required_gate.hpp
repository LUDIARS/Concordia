// Domain: ana-engine. Trusted policy and authenticated, decoded implementation events only.
// A test result never authorizes acceptance or publication.
#pragma once
#include "ana/surface/progress.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
namespace concordia::ana::workflows::required {
using progress::Row;
inline void require(bool ok) {
	if (!ok) throw std::invalid_argument("invalid required test input");
}
inline bool hex(const Row& v,std::size_t size) {
	if (!v.is_string()) return false;
	const auto& text=v.get_ref<const std::string&>();
	return text.size()==size && text.find_first_not_of("abcdef0123456789")==text.npos;
}
struct Ticket {
	std::string scope,pin,start;
	std::int64_t sequence;
	Row fixed;
};
template<class H>
Ticket inspect(const Row& policy,const Row& e,const Row& assignment,H hash) {
	require(policy.at("schema")==1 && policy.at("mandatory")==true && policy.at("scope")=="all-registered-producers" &&
		policy.at("acceptance")=="all-passed-with-evidence" && policy.at("formalAcceptance")==false && policy.at("merge")==false);
	require(e.is_object() && e.size()==10 && e.at("schema").is_number_integer() && e.at("schema")==1 &&
		e.at("issuer")==policy.at("issuer") && e.at("artifact")==policy.at("artifact"));
	const auto& events=policy.at("events");
	require(std::find(events.begin(),events.end(),e.at("event"))!=events.end());
	require(progress::id(e.at("repo")) && progress::id(e.at("candidate")) && hex(e.at("head"),40) && hex(e.at("base"),40) &&
		e.at("head")!=e.at("base") && e.at("sequence").is_number_integer() && e.at("sequence")>0 && e.at("sequence")<=9007199254740991LL);
	const auto& m=e.at("manifest");
	require(m.is_object() && m.size()==3 && m.at("version").is_number_integer() && m.at("version")==1 && hex(m.at("digest"),64));
	const auto& changes=m.at("changes");
	require(changes.is_array() && !changes.empty() && changes.size()<=128);
	std::string previous;
	Row parts=Row::array();
	for (const auto& c:changes) {
		require(c.is_object() && c.size()==3 && progress::id(c.at("id")) && c.at("before")!=c.at("after") &&
			(c.at("before").is_null() || hex(c.at("before"),64)) && (c.at("after").is_null() || hex(c.at("after"),64)));
		const auto id=c.at("id").get<std::string>();
		require(id>previous);
		previous=id;
		parts.push_back(Row::array({id,c.at("before"),c.at("after")}));
	}
	const auto digest=hash(Row::array({1,parts}).dump());
	require(m.at("digest")==digest);
	const auto scope=hash(Row::array({assignment.at("project"),policy.at("issuer"),e.at("repo"),e.at("candidate")}).dump());
	const auto pin=hash(Row::array({scope,e.at("head"),e.at("base"),digest,policy,assignment}).dump());
	return {scope,pin,"gate-"+pin,e.at("sequence").get<std::int64_t>(),
		{{"repo",e.at("repo")},{"head",e.at("head")},{"base",e.at("base")},{"manifest",digest},{"budget",policy.at("budget")}}};
}
// Each immutable observation must cover the entire required set, with independently resolved evidence.
inline std::string evaluate(const Row& policy,const Row& report,const Ticket& ticket) {
	const auto& pin=ticket.pin;
	if (!report.is_object() || report.size()!=3 || report.at("pin")!=pin || !progress::valid("revisor.review",report.at("result")) || report.at("result").at("head")!=ticket.fixed.at("head")) return "invalid";
	const auto& checks=policy.at("checks");
	const auto& proofs=report.at("proofs");
	const auto& tests=report.at("result").at("tests");
	require(checks.is_array() && !checks.empty() && proofs.is_object());
	std::set<std::string> seen;
	std::set<std::string> required;
	for (const auto& rule:checks) {
		require(rule.size()==4 && progress::id(rule.at("id")) && progress::id(rule.at("target")) && progress::id(rule.at("capability")) &&
			(rule.at("kind")=="service" || rule.at("kind")=="worker") && required.insert(rule.at("id").get<std::string>()).second);
	}
	bool failed=false,missing=tests.size()!=checks.size(),running=false;
	for (const auto& t:tests) {
		const auto id=t.at("name").get<std::string>();
		const auto rule=std::find_if(checks.begin(),checks.end(),[&](const Row& r){return r.at("id")==id;});
		if (rule==checks.end() || !seen.insert(id).second) return "invalid";
		const auto& state=t.at("state");
		if (state=="failed") failed=true;
		if (state=="running") running=true;
		if (state=="unrun") missing=true;
		if (state!="passed") continue;
		const auto ref=t.at("evidence").get<std::string>();
		if (ref=="pending" || !proofs.contains(ref)) {missing=true;continue;}
		const auto& proof=proofs.at(ref);
		if (proof.at("pin")!=pin || proof.at("check")!=*rule || proof.at("readable")!=true ||
			proof.at("state")!=state || !hex(proof.at("digest"),64)) return "invalid";
	}
	return failed?"failed":missing?"unrun":running?"running":"passed";
}
}
