// Domain: service-hub
// POST /v1/hub/notify の間引き (hub-status §5)。1 サービスあたり 10 秒に 1 回まで。
// 合図の中身は使わない。届いた合図はそのサービスを読み直すきっかけにだけなる。
#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>

namespace concordia::hub {

inline constexpr std::int64_t kNotifyIntervalMs = 10'000;

enum class NotifyDecision { accepted, throttled, unknown_service };

const char* notify_decision_name(NotifyDecision decision) noexcept;

class NotifyThrottle {
public:
	explicit NotifyThrottle(std::set<std::string> known_services, std::int64_t interval_ms = kNotifyIntervalMs);
	NotifyDecision offer(const std::string& service_code, std::int64_t now_ms);

private:
	std::set<std::string> known_;
	std::int64_t interval_ms_;
	std::map<std::string, std::int64_t> last_accepted_;
	std::mutex mutex_;
};

} // namespace concordia::hub
