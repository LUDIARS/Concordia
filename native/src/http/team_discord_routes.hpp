// Domain: http-interface
// チームの Discord を動かす口 (TS 版 src/api/team-role-assignment.ts・teams.ts の cards。計画の決定 61、P9)。http/org_routes が呼ぶ。
//   POST /v1/teams/:id/role-assignments[/by-tag]  登録した役職の付け外し (管理トークン)
//   POST /v1/teams/:id/cards  チームの面への報告カード (管理者か公開側でない loopback。朝礼などの道具が投げる)
#pragma once
#include "http/access.hpp"
#include "org/store.hpp"
#include "teams/runtime.hpp"

#include <lapilli/http/server.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

//@ で始まらず制御文字の無い役職の名前 (value は文字列)
bool is_team_role_name(const lapilli::json::Json& value);
//役職の付け外しの本文。形が違えば nullopt
std::optional<teams::RoleRequest> parse_role_request(const lapilli::json::Json& body);

//POST /:id/cards か。守りが他の書く口と違う
bool is_team_card_post(const lapilli::http::ServerRequest& request, const std::vector<std::string>& parts);
//POST /:id/role-assignments[/by-tag] か (Discord を待つ)
bool is_team_role_post(const lapilli::http::ServerRequest& request, const std::vector<std::string>& parts);

//上の 3 つの口に答える。discord が無ければ 503
lapilli::http::ServerResponse handle_team_card(org::Store& store, teams::TeamDiscord* discord, const lapilli::http::ServerRequest& request, const std::string& id);
lapilli::http::ServerResponse handle_team_role(org::Store& store, teams::TeamDiscord* discord, const lapilli::http::ServerRequest& request, const RequestContext& context,
	const std::vector<std::string>& parts);

} // namespace concordia::http
