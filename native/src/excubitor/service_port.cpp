// Domain: observability
#include "excubitor/service_port.hpp"

#include <algorithm>
#include <chrono>

namespace concordia::excubitor {

namespace {

bool valid(int port) {
	return port >= 1 && port <= 65535;
}

std::int64_t system_now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

std::optional<int> resolve_service_port(const std::optional<Service>& service) {
	if (!service) return std::nullopt;
	if (service->port) return service->port;
	return service->catalog_port;
}

std::vector<int> fallback_candidates(const std::optional<RememberedPort>& remembered, std::optional<int> declared,
	std::int64_t now, std::int64_t ttl_ms) {
	std::vector<int> candidates;
	if (remembered && valid(remembered->port) && now - remembered->at <= ttl_ms && now >= remembered->at) {
		candidates.push_back(remembered->port);
	}
	if (declared && valid(*declared) && std::find(candidates.begin(), candidates.end(), *declared) == candidates.end()) {
		candidates.push_back(*declared);
	}
	return candidates;
}

EndpointResolver::EndpointResolver(EndpointOptions options) : options_(std::move(options)) {
	if (!options_.now) options_.now = system_now_ms;
}

int EndpointResolver::resolve_port() {
	std::string lookup_state;
	try {
		const auto port = resolve_service_port(options_.find(options_.service_code));
		if (port) {
			const std::lock_guard lock(mutex_);
			remembered_ = RememberedPort{*port, options_.now()};
			return *port;
		}
		lookup_state = "Excubitor has no valid port for " + options_.service_code;
	} catch (const std::exception&) {
		//例外の本文 (接続先・理由) は載せない。結果の分からない通信の失敗と取り違えないため
		lookup_state = "Excubitor lookup failed";
	}
	std::optional<int> declared;
	if (options_.declared_port) {
		try {
			declared = options_.declared_port();
		} catch (const std::exception&) {
			declared.reset();
		}
	}
	std::optional<RememberedPort> remembered;
	{
		const std::lock_guard lock(mutex_);
		remembered = remembered_;
	}
	const auto candidates = fallback_candidates(remembered, declared, options_.now(), options_.ttl_ms);
	for (const int port : candidates) {
		if (options_.answers && options_.answers(port)) return port;
	}
	throw EndpointUnresolved(options_.service_code + " endpoint could not be resolved (" + lookup_state + "; " +
		std::to_string(candidates.size()) + " fallback candidate(s) did not answer as " + options_.service_code +
		"). The request was not sent to " + options_.service_code);
}

} // namespace concordia::excubitor
