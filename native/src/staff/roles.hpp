// Domain: governance
// 社員名簿の役職 → 権限 (TS 版 src/staff/roles.ts の写し。純関数だけ)。
// 役職は上位が下位を包含する (executive は manager の権限も持つ)。未登録 (nullopt) は staff 相当。
// 操作の表は TS 版と同じに保つ (Web UI の権限表がこの凡例を描く)。C++ 版の Cc はセッションを起動しないが、
// 表の中身は Discord / Slack (P6) とつなぐまで TS 版と揃えておく。
#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::staff {

enum class StaffRole { staff, manager, executive };

inline constexpr std::array<StaffRole, 3> kStaffRoles = {StaffRole::staff, StaffRole::manager, StaffRole::executive};

enum class StaffCapability {
	converse,
	reaction_workflow,
	session_spawn,
	session_control,
	session_end,
	merge_pr,
	kill_switch,
	host_shell,
	knowledge_intake,
};

inline constexpr std::array<StaffCapability, 9> kStaffCapabilities = {
	StaffCapability::converse, StaffCapability::reaction_workflow, StaffCapability::session_spawn,
	StaffCapability::session_control, StaffCapability::session_end, StaffCapability::merge_pr,
	StaffCapability::kill_switch, StaffCapability::host_shell, StaffCapability::knowledge_intake,
};

std::string_view role_name(StaffRole role);
//WebUI / Discord 応答の表示名
std::string_view role_label(StaffRole role);
std::optional<StaffRole> parse_role(std::string_view value);

std::string_view capability_name(StaffCapability capability);
std::string_view capability_label(StaffCapability capability);
StaffRole capability_min_role(StaffCapability capability);

//role が minimum 以上か。未登録 (nullopt) は staff 相当
bool role_at_least(std::optional<StaffRole> role, StaffRole minimum);
bool capability_allowed(std::optional<StaffRole> role, StaffCapability capability);
std::vector<StaffCapability> capabilities_for_role(StaffRole role);
//高いほうの役職。どちらも無ければ nullopt (= 未登録)
std::optional<StaffRole> higher_role(std::optional<StaffRole> a, std::optional<StaffRole> b);

} // namespace concordia::staff
