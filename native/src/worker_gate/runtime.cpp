// Domain: worker-gate
#include "worker_gate/runtime.hpp"

#include <utility>

namespace concordia::worker_gate {

namespace {

Assignments::Options assignment_options(const Runtime::Parts& parts) {
	Assignments::Options out;
	out.now_ms = parts.now_ms;
	out.site_exists = [sites = parts.sites](const std::string& site) { return sites->is_active(site); };
	for (const auto& [name, sites] : parts.others) {
		out.taken_names.insert(name);
		out.taken_sites.insert(sites.begin(), sites.end());
	}
	return out;
}

} // namespace

Runtime::Runtime(lapilli::sqlite::Database db, GateConfig config, const Parts& parts)
	: assignments_(std::move(db), assignment_options(parts)),
	  relay_({.has_scope = {}, .workers = {}, .serves = [this](const std::string& worker, const std::string& site) { return assignments_.serves(worker, site); }, .authority_open = parts.authority.open, .now_ms = parts.now_ms,
		  .log = parts.log}),
	  gate_({.url = config.url, .key = std::move(config.key), .authority = parts.authority, .port = config.port, .now_ms = parts.now_ms, .log = parts.log}, assignments_, relay_), on_change_(parts.authority.on_change) {
	relay_.attach({.ledger = parts.ledger, .sites = parts.sites, .state = parts.state, .harness = parts.harness});
	on_change_([this] { gate_.recheck(); });
}

Runtime::~Runtime() { on_change_({}); }

http::WorkerNodeRouteDeps node_routes(Runtime& runtime) {
	http::WorkerNodeRouteDeps out;
	out.list = [&runtime] { return runtime.workers(); };
	out.assign = [&runtime](const std::string& worker, const std::set<std::string>& sites, const std::string& by) -> std::string {
		using Assign = Assignments::Assign;
		switch (runtime.assignments().assign(worker, sites, by)) {
		case Assign::Made: break;
		case Assign::InvalidName: return "invalid_name";
		case Assign::InvalidSites: return "invalid_sites";
		case Assign::NameTaken: return "name_taken";
		case Assign::SiteTaken: return "site_taken";
		case Assign::TooMany: return "too_many_workers";
		}
		return {};
	};
	out.unassign = [&runtime](const std::string& worker) { return runtime.assignments().unassign(worker); };
	return out;
}

} // namespace concordia::worker_gate
