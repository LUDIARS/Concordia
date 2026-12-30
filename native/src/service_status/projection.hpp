// Domain: service-status
// 死活の表から、見せる分を選ぶ (TS 版 policy.ts の projectStatus / statusCandidates / statusChanges)。
// 選ぶのは名前や数を数える前 (CC-SS-02 CC-SS-03 CC-SS-04)。変化は前後の両方にあるものだけ (CC-SS-05)。
#pragma once
#include "service_status/snapshot.hpp"
#include "service_status/visibility.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::service_status {

struct StatusSelection {
	std::vector<std::string> sites;
	std::vector<std::string> services;
};

struct StatusProjection {
	std::vector<StatusSite> sites;
	std::vector<StatusService> services;
	std::vector<StatusService> running;
};

//selection が nullopt は本社の全体表示 (除外なし)
StatusProjection project_status(const StatusSnapshot& snapshot, const std::optional<StatusSelection>& selection, double now,
	const VisibilityPolicy& visibility = default_visibility_policy());

struct CandidateSite {
	std::string id;
	std::string name;
	bool operator==(const CandidateSite&) const = default;
};

struct CandidateService {
	std::string key;
	std::string site_id;
	std::string site_name;
	std::string code;
	std::string name;
	bool operator==(const CandidateService&) const = default;
};

struct StatusCandidates {
	std::vector<CandidateSite> sites;
	std::vector<CandidateService> services;
};

StatusCandidates status_candidates(const StatusSnapshot& snapshot, const std::vector<std::string>& site_ids,
	const VisibilityPolicy& visibility = default_visibility_policy());

struct StatusChange {
	std::string site_id;
	std::string code;
	std::string name;
	Health before = Health::unknown;
	Health after = Health::unknown;
	bool operator==(const StatusChange&) const = default;
};

std::vector<StatusChange> status_changes(const std::optional<std::vector<StatusService>>& previous,
	const std::vector<StatusService>& next);

} // namespace concordia::service_status
