// Domain: worker-gate
#include "worker_gate/runtime.hpp"

#include "shared/iso_time.hpp"

#include <utility>

namespace concordia::worker_gate {

namespace {

Tokens::Options token_options(const Runtime::Parts& parts) {
	Tokens::Options out{.now_ms = parts.now_ms, .site_exists = [sites = parts.sites](const std::string& site) { return sites->is_active(site); }, .taken_names = {}, .taken_sites = {}};
	for (const auto& [name, sites] : parts.others) {
		out.taken_names.insert(name);
		out.taken_sites.insert(sites.begin(), sites.end());
	}
	return out;
}

} // namespace

Runtime::Runtime(lapilli::sqlite::Database db, const GateConfig& config, const Parts& parts)
	: tokens_(std::move(db), token_options(parts)),
	  requests_(parts.now_ms),
	  //トークンは管制の手元で確かめるので、Cernere が止まっていても仕事を続ける
	  relay_({.has_scope = {}, .workers = {}, .serves = [this](const std::string& worker, const std::string& site) { return tokens_.serves(worker, site); }, .authority_open = [] { return true; }, .now_ms = parts.now_ms,
		  .log = parts.log}),
	  gate_({.url = config.url, .port = config.port, .now_ms = parts.now_ms, .log = parts.log}, tokens_, relay_) {
	relay_.attach({.ledger = parts.ledger, .sites = parts.sites, .state = parts.state, .harness = parts.harness, .think = parts.think, .loop = [this, parts](const std::string& worker, const std::string& body) { return loop(parts, worker, body); }, .review = parts.review});
}

session_runs::CallAnswer Runtime::loop(const Parts& parts, const std::string& worker, const std::string& body) {
	const auto site = tokens_.loop_site(worker);
	if (!site) return session_runs::error_answer(403, "loop_not_allowed");
	//トークンを出した後に失効した拠点
	if (!parts.sites->is_active(*site)) return session_runs::error_answer(403, "site_not_active");
	return parts.loop ? parts.loop(*site, body) : session_runs::error_answer(503, "loop_not_open");
}

http::WorkerTokenRouteDeps token_routes(Runtime& runtime) {
	http::WorkerTokenRouteDeps out;
	const auto told = [&runtime](const std::expected<Tokens::Issued, std::string>& issued) -> std::expected<http::IssuedToken, std::string> {
		if (!issued) return std::unexpected(issued.error());
		runtime.gate().recheck();
		return http::IssuedToken{issued->token, shared::format_iso_ms(issued->expires_at)};
	};
	out.list = [&runtime] { return runtime.gate().workers(); };
	out.issue = [&runtime, told](const std::string& worker, const std::set<std::string>& sites, int days, const std::string& by, const Trust& trust) { return told(runtime.tokens().issue(worker, sites, days, by, trust)); };
	out.rotate = [&runtime, told](const std::string& worker, int days, const std::string& by) { return told(runtime.tokens().rotate(worker, days, by)); };
	out.revoke = [&runtime](const std::string& worker, const std::string& by) {
		const bool done = runtime.tokens().revoke(worker, by);
		runtime.gate().recheck();
		return done;
	};
	out.revoke_issued_by = [&runtime](const std::string& issuer, const std::string& by) {
		auto ended = runtime.tokens().revoke_issued_by(issuer, by);
		runtime.gate().recheck();
		return ended;
	};
	out.open_request = [&runtime](const lapilli::Json& ask) -> std::optional<http::OpenedRequest> {
		auto opened = runtime.requests().open(ask);
		if (!opened) return std::nullopt;
		return http::OpenedRequest{std::move(opened->code), std::move(opened->key), shared::format_iso_ms(opened->expires_at)};
	};
	out.request_of = [&runtime](const std::string& code) { return runtime.requests().ask_of(code); };
	out.decide = [&runtime](const std::string& code, const std::function<lapilli::Json(const lapilli::Json&)>& run) { return runtime.requests().decide(code, run); };
	out.collect = [&runtime](const std::string& key) { return runtime.requests().collect(key); };
	return out;
}

} // namespace concordia::worker_gate
