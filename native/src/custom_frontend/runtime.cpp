// Domain: custom-frontend
#include "custom_frontend/runtime.hpp"

#include <utility>

namespace concordia::custom_frontend {

Runtime::Runtime(lapilli::sqlite::Database db, const FrontConfig& config, Parts parts)
	: book_(std::move(db), parts.clock),
	  reader_(parts.dispatch, parts.workflows, parts.clock.now_ms),
	  service_({.screens_url = "https://" + parts.public_host, .now_ms = parts.clock.now_ms, .log = parts.log}, book_, reader_),
	  gate_({.url = config.url, .port = config.port, .authorize_url = "https://" + parts.public_host + "/fronts/authorize", .push_every = parts.push_every, .now_ms = parts.clock.now_ms, .log = parts.log}, book_, service_),
	  screens_({.front_url = config.url.base, .loops_page = parts.loops_page, .operations_page = parts.operations_page, .joins_page = parts.joins_page, .now_ms = parts.clock.now_ms}, book_, gate_, parts.workflows),
	  lane_(2, 32),
	  sweeper_("front sweep", std::chrono::hours(1), [this] { book_.sweep(); }, parts.log, true) {}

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

lapilli::http::Handler Runtime::wrap(const http::Access& access, lapilli::http::Handler next) {
	//入口で Cernere に問い合わせて待つので、受ける糸では答えない
	return http::divert(
		[this, &access](const lapilli::http::ServerRequest& request) {
			return http::answer(access, [this](const lapilli::http::ServerRequest& r, const http::RequestContext& context) { return screens_.handle(r, context); }, request);
		},
		[](const lapilli::http::ServerRequest& request) { return Screens::owns(request.path); }, lane_, std::move(next));
}

} // namespace concordia::custom_frontend
