// Domain: federation-join
#include "federation_join/runtime.hpp"

#include <utility>

namespace concordia::federation_join {

Runtime::Runtime(lapilli::sqlite::Database db, const JoinConfig& config, Parts parts)
	: disconnect_(parts.disconnect),
	  book_(std::move(db), parts.federation->sites(), parts.clock),
	  gate_({.url = config.url, .port = config.port, .screen_url = "https://" + parts.public_host + "/joins", .now_ms = parts.clock.now_ms, .disconnect = parts.disconnect, .log = parts.log}, book_),
	  screens_({.url = config.url.base, .organization = config.organization, .is_owner = parts.is_owner, .check_join = std::move(parts.check_join), .loops_page = parts.loops_page, .operations_page = parts.operations_page, .fronts_page = parts.fronts_page,
		  .connected_sites = [federation = parts.federation] { return federation->connected_sites(); }, .declared_capacity = [federation = parts.federation](const std::string& site) { return federation->declared_capacity(site); },
		  .disconnect = parts.disconnect, .now_ms = parts.clock.now_ms, .log = parts.log}, book_),
	  lane_(2, 32),
	  sweeper_("federation join sweep", std::chrono::minutes(1), [this] { sweep(); }, parts.log, true) {
	parts.federation->set_join_port({.host = config.url.host, .port = config.ws_port, .on_connected = [this](const std::string& site) { book_.connected(site); }});
}

Runtime::~Runtime() { stop(); }

std::uint16_t Runtime::start() {
	const auto port = gate_.start();
	sweeper_.start();
	return port;
}

void Runtime::stop() {
	sweeper_.stop();
	gate_.stop();
	lane_.stop();
}

void Runtime::sweep() {
	for (const auto& site : book_.sweep()) {
		if (disconnect_) disconnect_(site);
	}
}

lapilli::http::Handler Runtime::wrap(const http::Access& access, lapilli::http::Handler next) {
	//入口で Cernere に問い合わせて待つので、受ける糸では答えない
	return http::divert(
		[this, &access](const lapilli::http::ServerRequest& request) {
			return http::answer(access, [this](const lapilli::http::ServerRequest& r, const http::RequestContext& context) { return screens_.handle(r, context); }, request);
		},
		[](const lapilli::http::ServerRequest& request) { return Screens::owns(request.path); }, lane_, std::move(next));
}

} // namespace concordia::federation_join
