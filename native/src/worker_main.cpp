// Domain: runtime-orchestration
#include "worker_main.hpp"

#include "app/health.hpp"
#include "chain/run_relay_client.hpp"
#include "chain/worker_config.hpp"
#include "http/local_names.hpp"
#include "http/slow_lane.hpp"
#include "http/worker_routes.hpp"

#include <lapilli/http/server.hpp>

#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

constexpr unsigned kLaneThreads = 4;	//管制の答えを待つ糸
constexpr std::size_t kLaneQueue = 32;

} // namespace

int run_worker(const concordia::config::Env& env) {
	using namespace concordia;
	const auto refuse = [](const std::string& reason) {
		std::cerr << "concordia: " << reason << "\n";
		return 2;
	};
	const auto log = [](const std::string& line) { std::cerr << "concordia: " + line + "\n"; };
	auto config = chain::read_worker_config(env, config::take_secret_env);
	if (!config) return refuse(config.error());

	lapilli::http::ServerOptions options;
	http::NameGateOptions names;
	try {
		options.host = env.get("CONCORDIA_HOST").value_or("127.0.0.1");
		if (!app::is_loopback_host(options.host)) return refuse("CONCORDIA_HOST must be a loopback address (internal API)");
		options.port = static_cast<std::uint16_t>(lapilli::http::resolve_port(env.get("CONCORDIA_PORT"), 11111, "CONCORDIA_PORT"));
		names.names = http::LocalNames::read(env);
		names.log = log;
	} catch (const std::invalid_argument& error) {
		return refuse(error.what());
	}
	options.limits.body_bytes = chain::kRunRelayMaxBody;
	options.limits.handler_timeout = chain::kRunRelayWait * 3;	//資格の取り直しを含む

	auto started = chain::ServiceLink::start(config->link, log);
	if (!started) return refuse(started.error());
	const std::shared_ptr<chain::ServiceLink> link = std::move(*started);
	chain::RunRelayClient control(link, config->control);
	const auto version = app::running_version([&env](const char* name) { return env.get(name); });
	const http::WorkerRouteDeps deps{.control = &control, .exchange_credential = std::move(config->exchange_credential), .health = [&control, version] {
										 auto out = app::liveness_json(version);
										 out["role"] = "worker";
										 out["control"] = lapilli::Json{{"connected", control.connected()}};
										 return out;
									 }};
	http::SlowLane lane(kLaneThreads, kLaneQueue);
	auto handler = http::lane_handler([&deps](const lapilli::http::ServerRequest& request) { return http::handle_worker(deps, request); },
		[](const lapilli::http::ServerRequest& request) { return !request.path.ends_with("/health"); }, lane);
	lapilli::http::Server server(options, http::name_gate(std::move(names), std::move(handler)));
	try {
		const auto bound = server.listen();
		std::cerr << "concordia: worker " << config->link.own_service << " listening on " << options.host << ":" << bound << "\n";
	} catch (const lapilli::http::ServerError& error) {
		std::cerr << "concordia: " << error.what() << "\n";
		return 1;
	}
	server.stop_on_signals();
	server.run();
	link->stop();	//待っている要求を戻してから、列を空にする
	lane.stop();
	return 0;
}
