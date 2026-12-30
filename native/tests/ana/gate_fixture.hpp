// Domain: ana-engine
// Loopback only. No production review, PR or dispatch transport.
// Thread-safety: thread-safe。持つのは変わらない見本だけ
#pragma once
#include "ana/workflows/required_gate.hpp"
#include "ana/fixture.hpp"
#include <lapilli/crypto.hpp>
#include "ana/surface/runtime.hpp"

namespace concordia::ana::test {
struct GateFixture {
	using Row=progress::Row;
	using Response=lapilli::http::ServerResponse;
	using Request=lapilli::http::ServerRequest;
	const Row policy=fixture("gates/implementation"), samples=fixture("gates/service-records");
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
	//画面の受け口が読む形。判定の済んだ物だけ
	static Row view(const workflows::GateAttempt& a) {
		Row row=a.fixed;
		row.update(Row{{"run",a.run},{"pin",a.pin},{"sequence",a.sequence},{"lastEvent",a.event},{"candidate",a.candidate},{"project",a.project},
			{"changed",a.changed},{"replaced",a.replaced},{"testStatus",a.status},{"checks",a.policy.at("checks")},{"report",a.report},
			{"receiptStep",a.policy.at("destination").at("receiptStep")},{"formalAcceptance",false},{"merge",false},{"synthetic",true}});
		return row;
	}
	static Row views(surface::Runtime& runtime) {
		Row rows=Row::array();
		for (const auto& a:runtime.gates()->latest()) {
			if (!a.run.empty() && a.judged_at!=0) rows.push_back(view(a));
		}
		return rows;
	}
	static Response refused(const workflows::Failure& why) {
		return Response::json(why.code=="forbidden"?403:why.code=="invalid"?422:409,Row{{"error",why.code}}.dump());
	}
	//通知の受け取りと記録は本物の台帳、検査の結果だけが合成
	Response enqueue(const Request& req,surface::Runtime& runtime,const Person& person) const {
		if (req.method!="POST" || req.header("x-concordia-admin-token")!="test-token" || req.header("sec-fetch-site")!="same-origin")
			return Response::json(403,"{}");
		if (req.body.size()>65536 || req.header("content-type")!="application/json") return Response::json(400,"{}");
		try {
			auto& gates=*runtime.gates();
			const Row e=lapilli::json::parse_strict(req.body);
			if (e.at("repo")!=samples.at("repo")) return Response::json(422,"{}");
			const auto accepted=gates.accept(samples.at("project"),e,person);
			if (!accepted) return refused(accepted.error());
			const auto report=read_service({accepted->scope,accepted->pin,{},accepted->sequence,accepted->fixed});
			const auto judged=gates.judge(accepted->id,report);
			if (!judged) return refused(judged.error());
			const auto started=gates.start(accepted->id,{{"size","heavy"},{"observation",judged->status=="passed"?"observed":"missing"}},person);
			if (!started) return refused(started.error());
			return Response::json(200,view(*started).dump());
		} catch (const std::exception&) {return Response::json(422,R"({"error":"invalid-event"})");}
	}
};
}
