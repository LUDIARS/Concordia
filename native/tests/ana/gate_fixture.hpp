// Domain: ana-engine. Loopback only. No production review, PR or dispatch transport.
#pragma once
#include "ana/workflows/required_gate.hpp"
#include "ana/fixture.hpp"
#include <lapilli/crypto.hpp>
#include <mutex>

namespace concordia::ana::test {
struct GateFixture {
	using Row=progress::Row;
	using Response=lapilli::http::ServerResponse;
	using Request=lapilli::http::ServerRequest;
	const Row policy=fixture("gates/implementation"), samples=fixture("gates/service-records");
	std::mutex mutex;
	std::map<std::string,Row> latest;
	static std::string hash(const std::string& text) {return lapilli::crypto::sha256_hex(text);}
	// Independent service fixture. The notification cannot assert results, modify the test plan or select a provider.
	Row read_service(const workflows::required::Ticket& ticket) const {
		const auto& cases=samples.at("profiles");
		const auto head=ticket.fixed.at("head").get<std::string>();
		const bool current=cases.contains(head) && cases.at(head).at("base")==ticket.fixed.at("base") &&
			cases.at(head).at("manifest")==ticket.fixed.at("manifest");
		const auto profile=current?cases.at(head).at("results"):Row::object();
		Row tests=Row::array(),proofs=Row::object();
		for (const auto& check:policy.at("checks")) {
			const auto id=check.at("id").get<std::string>();
			const auto status=profile.value(id,std::string("unrun"));
			const auto state=status=="missing-proof"?std::string("passed"):status;
			const auto evidence=state=="unrun" || state=="running" || status=="missing-proof"?std::string("pending"):"proof-"+hash(ticket.pin+id);
			tests.push_back({{"name",id},{"state",state},{"progress",state=="passed"?100:state=="running"?30:state=="failed"?65:0},
				{"reason",state=="failed"?"fixture-mismatch":""},{"evidence",evidence}});
			if (evidence!="pending") proofs[evidence]={{"pin",ticket.pin},{"check",check},{"readable",true},{"state",state},
				{"digest",hash(Row::array({ticket.pin,check,state}).dump())}};
		}
		Row result={{"review","review-"+ticket.pin.substr(0,16)},{"head",head},{"score",80},{"scale","0-100"},{"method","fixture-v1"},{"tests",tests}};
		return {{"pin",ticket.pin},{"result",result},{"proofs",proofs}};
	}
	Row views() {
		std::lock_guard guard(mutex);
		auto rows=Row::array();
		for (const auto& [_,row]:latest) rows.push_back(row);
		return rows;
	}
	template<class Send>
	Response enqueue(const Request& req,surface::Runtime& runtime,Send send) {
		using namespace workflows::required;
		if (req.method!="POST" || req.header("x-concordia-admin-token")!="test-token" || req.header("sec-fetch-site")!="same-origin")
			return Response::json(403,"{}");
		if (req.body.size()>65536 || req.header("content-type")!="application/json") return Response::json(400,"{}");
		try {
			std::lock_guard guard(mutex);
			const Row e=lapilli::json::parse_strict(req.body);
			const auto& dest=policy.at("destination");
			const auto expected=fixture(dest.at("sheet").get<std::string>());
			const auto project=samples.at("project").get<std::string>();
			require(e.at("repo")==samples.at("repo"));
			std::optional<workflows::Entry> active;
			for (const auto& item:runtime.workflows()->entries()) {
				if (item.project==project && dest.at("group")==item.group && dest.at("title")==item.title && item.active) {
					workflows::Draft draft{project,item.uid,0,item.group,item.title,expected.at("definition")};
					auto pinned=workflows::Book::compile(draft,item.uid,item.active);
					if (pinned && item.active_digest==pinned->digest) active=item;
				}
			}
			if (!active) return Response::json(409,R"({"error":"inactive-or-modified"})");
			Row assignment={{"project",project},{"flow",active->uid},{"flowDigest",active->active_digest}};
			auto ticket=inspect(policy,e,assignment,hash);
			auto old=latest.find(ticket.scope);
			Row changed=Row::array(),replaced=Row::array();
			if (old!=latest.end()) {
				auto& prior=old->second;
				if (ticket.sequence<prior.at("sequence").get<std::int64_t>() ||
					(ticket.sequence==prior.at("sequence").get<std::int64_t>() && prior.at("pin")!=ticket.pin))
					return Response::json(409,R"({"error":"stale-or-conflicting"})");
				if (prior.at("pin")==ticket.pin) {
					prior["sequence"]=ticket.sequence;
					prior["lastEvent"]=e.at("event");
					return Response::json(200,prior.dump());
				}
				replaced=prior.at("replaced");
				replaced.push_back(prior.at("run"));
				for (const auto key:{"head","base","manifest"}) if (prior.at(key)!=ticket.fixed.at(key)) changed.push_back(key);
				if (changed.empty()) changed.push_back("policy");
				// Returning to an older revision still requires a new run.
				ticket.start="gate-"+hash(ticket.pin+prior.at("run").get<std::string>());
			}
			const auto report=read_service(ticket);
			const auto status=evaluate(policy,report,ticket);
			Row resolved=ticket.fixed;
			resolved["size"]="heavy";
			resolved["observation"]=status=="passed"?"observed":"missing";
			Row inputs=Row::object();
			for (const auto& [field,name]:dest.at("inputs").items()) inputs[field]=resolved.at(name.get<std::string>());
			Row packet=assignment;
			packet.update(Row{{"startKey",ticket.start},{"title",dest.at("title")},{"inputs",inputs}});
			auto request=req;
			request.path=request.target="/v1/ana/runs";
			request.query.clear();
			request.body=packet.dump();
			auto response=send(request);
			if (response.status!=200) return response;
			const Row result=lapilli::json::parse_strict(response.body);
			auto row=ticket.fixed;
			row.update(Row{{"run",result.at("run").at("id")},{"pin",ticket.pin},{"sequence",ticket.sequence},{"lastEvent",e.at("event")},
				{"candidate",e.at("candidate")},{"project",project},{"changed",changed},{"replaced",replaced},{"testStatus",status},{"checks",policy.at("checks")},
				{"report",report},{"receiptStep",dest.at("receiptStep")},{"formalAcceptance",false},{"merge",false},{"synthetic",true}});
			latest[ticket.scope]=row;
			return Response::json(200,row.dump());
		} catch (const std::exception&) {return Response::json(422,R"({"error":"invalid-event"})");}
	}
};
}
