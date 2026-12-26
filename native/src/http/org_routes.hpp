// Domain: http-interface
// 組織の登録簿の口 (TS 版 src/api/{departments,teams,requester-profiles,subsidiary}.ts の写し。計画の決定 59、P9)。
//   GET|POST /v1/departments・GET|PATCH /v1/departments/:id・POST /v1/departments/:id/{archive|restore}
//   GET|POST /v1/teams・PATCH /v1/teams/:id・POST /v1/teams/:id/{suspend|resume}
//   GET|PUT  /v1/requester-profiles・DELETE /v1/requester-profiles/:id
//   GET|POST /v1/subsidiaries・GET|PATCH|DELETE /v1/subsidiaries/:id・PUT /:id/{deploy-notify|deploy-notify-projects}・
//     GET /:id/requests・GET|POST /:id/locks・DELETE /:id/locks/:platform/:userId・POST /:id/{start|stop|restart}・GET /:id/discord/channels[/:channelId/messages]
// 組織モードのときだけ答える (ソロでは 404。運用モードの §1.3)。
// 読むのは管理者か公開側でない loopback、書くのは管理トークンが一致し CONCORDIA_ORG_WRITE=1 のときだけ (決定 23 と同じ。TS 版は多くが入口の境界だけ)。
//   POST /v1/teams/:id/{role-assignments[/by-tag]|cards}  (http/team_discord_routes.hpp。CONCORDIA_TEAM_DISCORD=1 のとき。計画の決定 61)
// 写さない物 (理由付きの 404 か 503): チームのコストの系列、子会社の所有する委託の編集 (Cc はセッションを起こさない)。
#pragma once
#include "http/access.hpp"
#include "notify/discord_rest.hpp"
#include "org/registry.hpp"
#include "shared/secret_box.hpp"
#include "teams/runtime.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>

namespace concordia::http {

struct OrgRouteDeps {
	bool org_mode = false;
	bool write_enabled = false;
	org::Store* store = nullptr;	//無ければ 503 org_registry_unavailable
	org::Clock clock;
	const notify::DiscordRest* headquarters_rest = nullptr;	//子会社の Discord を読むための本社の Bot (読むだけ)。無ければ 503
	const shared::SecretBox* secret_box = nullptr;	//子会社の Bot トークンの暗号化。無ければトークンの書き込みは 503
	teams::TeamDiscord* team_discord = nullptr;	//チームの Discord の機能。無ければ登録だけを変える
	std::function<bool()> thinking_messages;	//部署の表示の方針が「全体に従う」ときの思考の表示。無ければ false
};

//Discord を待つ口か (I/O の糸から外す)
bool org_routes_need_lane(const lapilli::http::ServerRequest& request);

//path が上の 4 つの根の下なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_org(const OrgRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
