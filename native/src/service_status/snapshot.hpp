// Domain: service-status
// サービスの死活の表 (Excubitor の観測から作る)。TS 版 src/service-status/policy.ts の型を写す。
#pragma once
#include <optional>
#include <string>
#include <vector>

namespace concordia::service_status {

enum class Health { up, down, unknown, unmonitored };

const char* health_name(Health health) noexcept;

struct StatusSite {
	std::string id;
	std::string name;
	bool self = false;
	bool connected = false;
	bool stale = false;

	bool operator==(const StatusSite&) const = default;
};

struct StatusService {
	std::string site_id;
	std::string code;
	std::string name;
	std::optional<std::string> project;
	std::optional<std::string> repository;
	Health state = Health::unknown;
	//JS の数値 (epoch ミリ秒)
	std::optional<double> checked_at;

	bool operator==(const StatusService&) const = default;
};

struct StatusSnapshot {
	double generated_at = 0;
	double stale_after_ms = 0;
	std::vector<StatusSite> sites;
	std::vector<StatusService> services;
};

//`${encodeURIComponent(siteId)}/${encodeURIComponent(code)}`
std::string status_service_key(const std::string& site_id, const std::string& code);

} // namespace concordia::service_status
