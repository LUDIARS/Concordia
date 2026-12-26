// Domain: web-access
// 管理操作をする人の確認 (TS 版 src/admin/admin-actor.ts と同じ)。
// 本人だけが知る管理トークン (CONCORDIA_ADMIN_TOKEN) をヘッダー x-concordia-admin-token で受け、一致したときだけ通す。
//  - トークンが Cc に設定されていなければ全て断る (fail-closed)。
//  - 比較は定数時間 (両辺を SHA-256 にしてから比べる)。
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace concordia::web_sso {

inline constexpr std::string_view kAdminTokenHeader = "x-concordia-admin-token";
inline constexpr std::string_view kAdminTokenEnv = "CONCORDIA_ADMIN_TOKEN";

enum class AdminActor { Allowed, NotConfigured, Missing, Mismatch };

//presented はヘッダーの値 (前後の空白を落としてから)。無ければ nullopt
AdminActor decide_admin_actor(const std::optional<std::string>& presented, const std::optional<std::string>& configured);

} // namespace concordia::web_sso
