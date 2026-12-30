// Domain: http-interface
// GitHub Issue ワークフローの設定と Revisor の workflow token の管理の口 (TS 版 src/api/github-admin.ts・revisor-admin.ts の PUT の写し。計画の決定 53)。
//   GET        /v1/admin/github                  設定の値・opt-in のプロジェクト・観測した login の名簿 (secret は set だけ)
//   PUT|DELETE /v1/admin/github/webhook-secret   共通かリポジトリ別の webhook secret (PUT で省くと作って 1 度だけ返す)
//   PUT        /v1/admin/revisor/config          workflow token の保存と消去 (GET は http/pr_routes)
// ワークフローそのもの (Issue の取り込み・webhook の受け口) は http/github_routes と github_issues/ にある。ここは TS 版と同じ DB の設定だけを扱う。
#pragma once
#include "config/env.hpp"
#include "http/access.hpp"
#include "projects/registry.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct IntegrationAdminDeps {
	settings::ConfigTables* tables = nullptr;	//無ければ 503 admin_settings_unavailable
	const config::Env* env = nullptr;
	bool writable = false;
	const projects::ProjectCodesRepository* projects = nullptr;
	//github_actors を読む接続 (要求のたびに開く)。無い・表が無ければ名簿は空
	std::function<std::optional<lapilli::sqlite::Database>()> open_db;
	std::function<void(const std::string& message)> log;
};

std::optional<lapilli::http::ServerResponse> handle_integration_admin(const IntegrationAdminDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
