// Domain: http-interface
// 組織の辞書の口 (計画の決定 68・69、P9-7)。
//   GET|POST /v1/harness-rules・PATCH|DELETE /v1/harness-rules/:id  共通ルール (TS 版 src/api/harness-rules.ts)
//   GET|PUT /v1/rules・PATCH|DELETE /v1/rules/:id・POST /v1/rules/:id/{toggle|rollback}・GET /v1/rules/:id/versions・/log・/event-kinds
//     運用ルール (TS 版 src/api/rules.ts と rules-patrol.ts の版の部分)
//   GET /v1/skills[/history|/catalog]・POST /v1/skills/{snapshot|refresh}  スキル (TS 版 src/api/skills.ts)
// 組織モードのときだけ答える。読むのは管理者か公開側でない loopback、書くのは管理トークンと CONCORDIA_ORG_WRITE=1 (決定 59 と同じ)。
// 写さない物: ルールを動かす部分。巡回のルール (config_version=2) は見る・止める・消すだけで、書くと TS 版の未配線と同じ 503 patrol_unavailable。
//   /v1/rules/{assist|sources|knowledge|preview|runs|service-events}・/:id/learning は理由付きの 404。
#pragma once
#include "dictionary/skills.hpp"
#include "http/access.hpp"
#include "org/store.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct DictionaryRouteDeps {
	bool org_mode = false;
	bool write_enabled = false;
	org::Store* store = nullptr;	//無ければ 503 dictionary_unavailable
	org::Store* registry = nullptr;	//持ち主の子会社が在るか
	dictionary::SkillCatalog* catalog = nullptr;
	org::Clock clock;
};

std::optional<lapilli::http::ServerResponse> handle_dictionary(const DictionaryRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
