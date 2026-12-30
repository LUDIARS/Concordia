// Domain: http-interface
// リアクション操作 (RWF) の設定の口 (TS 版 src/api/register-chat.ts の /v1/admin/reaction-*・src/api/reaction-skill-workflows.ts の写し。計画の決定 71)。
//   GET|PUT /v1/admin/reaction-workflow                入切と、権限の要る操作を行える人の数
//   GET|PUT /v1/admin/reaction-mappings・DELETE …/:emoji  絵文字 → 操作の上書き
//   GET|PUT /v1/admin/reaction-action-policies          操作ごとの権限・子会社の可否
//   GET|PUT /v1/admin/reaction-skill-workflows・POST …/presets・DELETE …/:emoji  絵文字 → スキル
//   POST    /v1/reaction-workflow/migrate-builtin       スキルの宣言から割り当てを作る
// 守りは http/admin_guard。書く側は CONCORDIA_REACTIONS=1 のときだけ (切なら 503 reactions_disabled)。設定の workflow.reaction が切なら 409。
#pragma once
#include "config/env.hpp"
#include "dictionary/skills.hpp"
#include "http/access.hpp"
#include "reactions/entries.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/http/server.hpp>

namespace concordia::http {

struct ReactionRouteDeps {
	bool write_enabled = false;
	settings::ConfigTables* tables = nullptr;	//無ければ 503 reactions_unavailable
	const config::Env* env = nullptr;
	reactions::EntryFile* entries = nullptr;
	dictionary::SkillCatalog* catalog = nullptr;
	//merge_pr を持つ人の数 (Discord, Slack)
	std::function<std::pair<std::int64_t, std::int64_t>()> authorized;
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_reactions(const ReactionRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
