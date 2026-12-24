// Domain: http-interface
// チームの議論の投稿の添付を取り直す口 (TS 版 src/api/team-discussion-attachments.ts。計画の決定 71、P9-11)。
//   GET /v1/teams/:id/discussion/messages/:messageId/attachments
// 記録にある投稿だけを対象に、Discord から取り直してこの機械の一時フォルダへ保存し、その場所を返す。
// 返すのは手元の道具 (skills/discord-notion-sync) 向けの場所なので、管理者か公開側でない loopback だけが読める。
#pragma once
#include "discussion/attachments.hpp"
#include "discussion/store.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct DiscussionRouteDeps {
	discussion::DiscussionStore* store = nullptr;	//無ければ 503 team_discussion_unavailable
	const discussion::AttachmentDeps* attachments = nullptr;	//Discord が無ければ 503 discord_read_unavailable
};

std::optional<lapilli::http::ServerResponse> handle_discussion(const DiscussionRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);
//Discord を読むので作業の列で答える
bool discussion_routes_need_lane(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
