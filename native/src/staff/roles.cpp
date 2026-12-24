// Domain: governance
#include "staff/roles.hpp"

namespace concordia::staff {

namespace {

int rank(StaffRole role) {
	switch (role) {
	case StaffRole::staff: return 0;
	case StaffRole::manager: return 1;
	case StaffRole::executive: return 2;
	}
	return 0;
}

} // namespace

std::string_view role_name(StaffRole role) {
	switch (role) {
	case StaffRole::staff: return "staff";
	case StaffRole::manager: return "manager";
	case StaffRole::executive: return "executive";
	}
	return "staff";
}

std::string_view role_label(StaffRole role) {
	switch (role) {
	case StaffRole::staff: return "ヒラ社員";
	case StaffRole::manager: return "管理職";
	case StaffRole::executive: return "執行役員";
	}
	return "ヒラ社員";
}

std::optional<StaffRole> parse_role(std::string_view value) {
	for (const auto role : kStaffRoles) {
		if (role_name(role) == value) return role;
	}
	return std::nullopt;
}

std::string_view capability_name(StaffCapability capability) {
	switch (capability) {
	case StaffCapability::converse: return "converse";
	case StaffCapability::reaction_workflow: return "reaction_workflow";
	case StaffCapability::session_spawn: return "session_spawn";
	case StaffCapability::session_control: return "session_control";
	case StaffCapability::session_end: return "session_end";
	case StaffCapability::merge_pr: return "merge_pr";
	case StaffCapability::kill_switch: return "kill_switch";
	case StaffCapability::host_shell: return "host_shell";
	case StaffCapability::knowledge_intake: return "knowledge_intake";
	}
	return "converse";
}

std::string_view capability_label(StaffCapability capability) {
	switch (capability) {
	case StaffCapability::converse: return "会話 (chat / inject)";
	case StaffCapability::reaction_workflow: return "リアクションワークフローの発火 (指示の簡略化)";
	case StaffCapability::session_spawn: return "セッションの起動 (spawn)";
	case StaffCapability::session_control: return "セッションの運用操作 (effort 変更・プラン判断・訂正・実行設定・管理面)";
	case StaffCapability::session_end: return "セッションの終了 (end-session)";
	case StaffCapability::merge_pr: return "PR のマージ";
	case StaffCapability::kill_switch: return "キルスイッチ (サービス起動・再起動)";
	case StaffCapability::host_shell: return "ホストの PowerShell 実行 (実行者の指定も必要)";
	case StaffCapability::knowledge_intake: return "ナレッジ取り込み (📚 リアクション)";
	}
	return "";
}

StaffRole capability_min_role(StaffCapability capability) {
	switch (capability) {
	case StaffCapability::converse:
	case StaffCapability::reaction_workflow:
	case StaffCapability::session_spawn:
		return StaffRole::staff;
	case StaffCapability::session_control:
	case StaffCapability::session_end:
	case StaffCapability::merge_pr:
	case StaffCapability::knowledge_intake:
		return StaffRole::manager;
	case StaffCapability::kill_switch:
	case StaffCapability::host_shell:
		return StaffRole::executive;
	}
	return StaffRole::executive;
}

bool role_at_least(std::optional<StaffRole> role, StaffRole minimum) {
	return rank(role.value_or(StaffRole::staff)) >= rank(minimum);
}

bool capability_allowed(std::optional<StaffRole> role, StaffCapability capability) {
	return role_at_least(role, capability_min_role(capability));
}

std::vector<StaffCapability> capabilities_for_role(StaffRole role) {
	std::vector<StaffCapability> out;
	for (const auto capability : kStaffCapabilities) {
		if (capability_allowed(role, capability)) out.push_back(capability);
	}
	return out;
}

std::optional<StaffRole> higher_role(std::optional<StaffRole> a, std::optional<StaffRole> b) {
	if (!a) return b;
	if (!b) return a;
	return rank(*a) >= rank(*b) ? a : b;
}

} // namespace concordia::staff
