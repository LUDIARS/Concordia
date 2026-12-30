// Domain: governance
// capability 判定の共通入口 (TS 版 src/staff/capability-authorization.ts と hq-staff-roles.ts の写し)。
// converse 以外は、その Cc の持ち主だけが行える。持ち主は役職によらずすべての操作を行え、持ち主でない人は役職が
// 何であっても断る。役職は監査の記録に添えるだけ。
// 本社から配られた役職 (SPEC-FED-STAFF-ROLES) は拠点の schema_meta に JSON で置かれ、拠点の名簿と比べて高いほうを使う。
#pragma once
#include "staff/owner_principal.hpp"
#include "staff/roles.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::staff {

inline constexpr std::string_view kHqStaffRolesKey = "federation.site.hq_staff_roles";

struct StaffCapabilityDecision {
	bool allowed = false;
	std::string detail;
};

struct StaffCapabilityAuthorization {
	bool allowed = false;
	std::optional<StaffRole> role;
	std::string detail;
};

bool is_owner_only_capability(StaffCapability capability);
//名簿を読まずに可否だけを決める
StaffCapabilityDecision decide_staff_capability(const InputAuthorityResolver& authority, Platform platform,
	std::string_view user_id, StaffCapability capability);
//可否は decide_staff_capability と同じ。role は名簿から引いた値をそのまま添える
StaffCapabilityAuthorization authorize_staff_capability(std::optional<StaffRole> role, const InputAuthorityResolver& authority,
	Platform platform, std::string_view user_id, StaffCapability capability);

struct HqStaffRole {
	Platform platform;
	std::string user_id;
	StaffRole role;	//manager か executive だけ
	bool operator==(const HqStaffRole&) const = default;
};

//壊れた値・形の違う行は捨てる (権限を与える側に倒さない)
std::vector<HqStaffRole> parse_hq_staff_roles(const std::optional<std::string>& raw);
std::string serialize_hq_staff_roles(const std::vector<HqStaffRole>& roles);
std::optional<StaffRole> hq_role_of(const std::vector<HqStaffRole>& roles, Platform platform, std::string_view user_id);

} // namespace concordia::staff
