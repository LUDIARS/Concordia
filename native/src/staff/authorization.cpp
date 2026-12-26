// Domain: governance
#include "staff/authorization.hpp"

#include <lapilli/json.hpp>

namespace concordia::staff {

using lapilli::json::Json;

bool is_owner_only_capability(StaffCapability capability) {
	return capability != StaffCapability::converse;
}

StaffCapabilityDecision decide_staff_capability(const InputAuthorityResolver& authority, Platform platform,
	std::string_view user_id, StaffCapability capability) {
	if (!is_owner_only_capability(capability)) {
		if (capability_allowed(std::nullopt, capability)) return {true, "authorized"};
		return {false, std::string(capability_label(capability)) + " is not allowed"};
	}
	if (is_owner_by(authority, platform, user_id)) return {true, "authorized (owner)"};
	return {false, std::string(capability_label(capability)) +
		" is limited to the owner of this Concordia; requester is not the owner"};
}

StaffCapabilityAuthorization authorize_staff_capability(std::optional<StaffRole> role, const InputAuthorityResolver& authority,
	Platform platform, std::string_view user_id, StaffCapability capability) {
	auto decision = decide_staff_capability(authority, platform, user_id, capability);
	return {decision.allowed, role, std::move(decision.detail)};
}

std::vector<HqStaffRole> parse_hq_staff_roles(const std::optional<std::string>& raw) {
	std::vector<HqStaffRole> out;
	if (!raw || raw->empty()) return out;
	const auto value = lapilli::json::try_parse(*raw);
	if (!value || !value->is_array()) return out;
	for (const auto& row : *value) {
		if (!row.is_object()) continue;
		const auto platform = row.find("platform");
		const auto user_id = row.find("user_id");
		const auto role = row.find("role");
		if (platform == row.end() || !platform->is_string()) continue;
		if (user_id == row.end() || !user_id->is_string() || user_id->get<std::string>().empty()) continue;
		if (role == row.end() || !role->is_string()) continue;
		const auto parsed_platform = parse_platform(platform->get<std::string>());
		const auto parsed_role = parse_role(role->get<std::string>());
		if (!parsed_platform || !parsed_role || *parsed_role == StaffRole::staff) continue;
		out.push_back({*parsed_platform, user_id->get<std::string>(), *parsed_role});
	}
	return out;
}

std::string serialize_hq_staff_roles(const std::vector<HqStaffRole>& roles) {
	Json array = Json::array();
	for (const auto& row : roles) {
		if (row.user_id.empty() || row.role == StaffRole::staff) continue;
		Json item = Json::object();
		item["platform"] = std::string(platform_name(row.platform));
		item["user_id"] = row.user_id;
		item["role"] = std::string(role_name(row.role));
		array.push_back(std::move(item));
	}
	return lapilli::json::stringify(array);
}

std::optional<StaffRole> hq_role_of(const std::vector<HqStaffRole>& roles, Platform platform, std::string_view user_id) {
	for (const auto& row : roles) {
		if (row.platform == platform && row.user_id == user_id) return row.role;
	}
	return std::nullopt;
}

} // namespace concordia::staff
