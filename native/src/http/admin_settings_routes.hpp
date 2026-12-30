// Domain: http-interface
// 設定の登録簿と運転の設定の口 (TS 版 src/api/settings.ts と register-core.ts・register-chat.ts の /v1/admin/* の写し。計画の決定 52)。
//   GET|PUT /v1/admin/settings                 登録簿の全項目 (秘密は set だけ)・キーごとの更新 { updates: { <key>: <value> } }
//   GET     /v1/admin/state                    運転の設定のまとめ
//   GET|PUT /v1/admin/{chat-mute|rules-enabled|cc-workflow|revisor-auto-submit|delegation-watchdog|workspace-root|workspace-roots|github-org}
//   GET     /v1/admin/workflows・PUT /v1/admin/workflows/:key
//   PUT     /v1/admin/{harness-strong-impl-models|mention-user-id}
//   GET     /v1/admin/cron-jobs・PUT /v1/admin/cron-jobs/:name[/agent]   定時ジョブ (委託の起動) は C++ 版に無いので空・404
// 守りは http/admin_guard。書く側は CONCORDIA_ADMIN_SETTINGS=1 のときだけ (切なら 503 admin_settings_disabled)。
#pragma once
#include "config/env.hpp"
#include "http/access.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct AdminSettingsDeps {
	//無ければ 503 admin_settings_unavailable (DB が無い)
	settings::ConfigTables* tables = nullptr;
	const config::Env* env = nullptr;
	bool writable = false;
	//読めない・書けないときの記録 (値は渡さない)
	std::function<void(const std::string& message)> log;
};

std::optional<lapilli::http::ServerResponse> handle_admin_settings(const AdminSettingsDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
