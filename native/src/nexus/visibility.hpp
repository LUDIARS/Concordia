// Domain: nexus-intake
// 拠点から受けた行を誰に見せるか (観測・使用量と同じ決まり)。管理者には全部、持ち主には自分の拠点、それ以外の人には何も見せない。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "hub/hub_board.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::nexus {

//拠点 ID → Cernere の利用者 ID (CONCORDIA_NEXUS_OWNERS) から、その人の拠点
inline std::vector<std::string> own_sites(const std::map<std::string, std::string>& owners, const hub::Viewer& viewer) {
	std::vector<std::string> out;
	for (const auto& [site, owner] : owners) {
		if (viewer.user_id && *viewer.user_id == owner) out.push_back(site);
	}
	return out;
}
//見せてよい拠点。nullopt は全部 (管理者)
inline std::optional<std::vector<std::string>> visible_sites(const std::map<std::string, std::string>& owners, const hub::Viewer& viewer) {
	if (viewer.is_admin) return std::nullopt;
	return own_sites(owners, viewer);
}

} // namespace concordia::nexus
