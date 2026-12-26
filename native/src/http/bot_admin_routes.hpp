// Domain: http-interface
// Discord と Slack の接続の設定と操作 (TS 版 src/api/register-chat.ts の /v1/admin/discord/*・src/api/slack-admin.ts の写し。計画の決定 53)。
//   GET|PUT /v1/admin/{discord|slack}/config            状態 (トークンは set だけ) と更新
//   POST    /v1/admin/{discord|slack}/{start|stop|restart}   常駐の接続 (Gateway・Socket Mode) の操作
//   GET|PUT /v1/admin/slack/{member-map|always-invite}
// 守りは http/admin_guard。DB へ書くのは CONCORDIA_ADMIN_SETTINGS=1 のときだけ。
// TS 版との違い: 接続の値 (トークン・ギルドなど) は起動のときに読むので、保存した後の restart は { ok: true, status: "process_restart_required" } を返す
// (繋ぎ直しても古い値のままなのに「反映した」と見せない)。
#pragma once
#include "app/bot_switch.hpp"
#include "config/env.hpp"
#include "http/access.hpp"
#include "settings/config_tables.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct BotAdminDeps {
	settings::ConfigTables* tables = nullptr;	//無ければ 503 admin_settings_unavailable
	const config::Env* env = nullptr;
	bool writable = false;
	app::BotSwitch* discord = nullptr;
	app::BotSwitch* slack = nullptr;
	std::function<void(const std::string& message)> log;
};

//接続を閉じるのを待つので、I/O の糸から外して答える口か
bool bot_admin_needs_lane(const lapilli::http::ServerRequest& request);

std::optional<lapilli::http::ServerResponse> handle_bot_admin(const BotAdminDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
