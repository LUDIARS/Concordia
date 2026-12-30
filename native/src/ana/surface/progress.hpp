// Domain: ana-engine. Post-decode projection only. Not a transport, credential or event receiver.
#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <cstdint>
namespace concordia::ana::progress {
using Row=nlohmann::ordered_json;
enum class Change { applied, invalid, stale, gap };
inline bool id(const Row& v,std::size_t max=96) {
	if (!v.is_string()) return false;
	const auto& s=v.get_ref<const std::string&>();
	return !s.empty() && s.size()<=max && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")==s.npos;
}
inline bool percent(const Row& v) {return v.is_number_integer() && v>=0 && v<=100;}
inline bool valid(const std::string& type,const Row& x) {
	if (!x.is_object()) return false;
	if (type=="actio.task") {
		const auto& mode=x.at("state");
		return x.size()==6 && id(x.at("task")) && percent(x.at("progress")) && x.at("runnable").is_boolean() &&
			x.at("stalled").is_boolean() && id(x.at("ref")) && (mode=="decision" || mode=="delegated" || mode=="held");
	}
	if (type!="revisor.review" || x.size()!=6 || !id(x.at("review")) || !id(x.at("head"),40) ||
		x.at("head").get_ref<const std::string&>().size()!=40 ||
		x.at("head").get_ref<const std::string&>().find_first_not_of("0123456789abcdef")!=std::string::npos ||
		!percent(x.at("score")) || x.at("scale")!="0-100" || !id(x.at("method")) ||
		!x.at("tests").is_array() || x.at("tests").empty() || x.at("tests").size()>64) return false;
	for (const auto& t:x.at("tests")) {
		if (!t.is_object() || t.size()!=5 || !id(t.at("name")) || !percent(t.at("progress")) || !id(t.at("evidence"))) return false;
		const auto& state=t.at("state");
		if (!(state=="running" || (state=="passed" && t.at("progress")==100) || state=="failed" ||
			(state=="unrun" && t.at("progress")==0))) return false;
		if (state=="failed" ? !id(t.at("reason")) : t.at("reason")!="") return false;
	}
	return true;
}
// The caller obtains Identity from trusted assignment and peer metadata, never from payload fields.
struct Identity {
	std::string tenant, worker, run, type, chain, resource, head;
	int generation;
	bool operator==(const Identity&) const=default;
};
struct Projection {
	Identity assigned;
	std::int64_t sequence=0, observed=0;
	Row payload=Row::object();
	bool gap=false;
	Change ingest(const Identity& peer,const Row& e,std::int64_t now,bool full=false) {
		if (peer!=assigned || !e.is_object() || e.size()!=8) return Change::invalid;
		try {
			if (e.at("type")!=assigned.type || !e.at("version").is_number_integer() || e.at("version")!=1 ||
				e.at("runId")!=assigned.run || e.at("workerId")!=assigned.worker || e.at("chain")!=assigned.chain ||
				!e.at("sequence").is_number_integer() || !e.at("observedAt").is_number_integer()) return Change::invalid;
			const auto seq=e.at("sequence").get<std::int64_t>(), at=e.at("observedAt").get<std::int64_t>();
			if (seq<=sequence || at<observed || at<=0 || at>now) return Change::stale;
			if (!full && (gap || seq-1!=sequence)) {gap=true;return Change::gap;}
			auto candidate=full?Row::object():payload;
			if (!e.at("payload").is_object()) return Change::invalid;
			candidate.update(e.at("payload"));
			if (!valid(peer.type,candidate)) return Change::invalid;
			if (peer.type=="actio.task" ? candidate.at("task")!=peer.resource :
				candidate.at("review")!=peer.resource || candidate.at("head")!=peer.head) return Change::invalid;
			payload=std::move(candidate);
			sequence=seq;observed=at;gap=false;
			return Change::applied;
		} catch (const Row::exception&) {return Change::invalid;}
	}
	Row view() const {
		return {{"workerId",assigned.worker},{"runId",assigned.run},{"type",assigned.type},{"sequence",sequence},
			{"observedAt",observed},{"gap",gap},{"payload",payload}};
	}
};
}
