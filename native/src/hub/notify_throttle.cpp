// Domain: service-hub
// @spec Hub の状態の口 (`GET /v1/hub/status`) / 5. 読み方
#include "hub/notify_throttle.hpp"

namespace concordia::hub {

const char* notify_decision_name(NotifyDecision decision) noexcept {
	switch (decision) {
	case NotifyDecision::accepted: return "accepted";
	case NotifyDecision::throttled: return "throttled";
	case NotifyDecision::unknown_service: return "unknown_service";
	}
	return "unknown_service";
}

NotifyThrottle::NotifyThrottle(std::set<std::string> known_services, std::int64_t interval_ms)
	: known_(std::move(known_services)), interval_ms_(interval_ms) {}

NotifyDecision NotifyThrottle::offer(const std::string& service_code, std::int64_t now_ms) {
	if (known_.count(service_code) == 0) return NotifyDecision::unknown_service;
	const std::lock_guard lock(mutex_);
	const auto it = last_accepted_.find(service_code);
	if (it != last_accepted_.end() && now_ms - it->second < interval_ms_) return NotifyDecision::throttled;
	last_accepted_[service_code] = now_ms;
	return NotifyDecision::accepted;
}

} // namespace concordia::hub
