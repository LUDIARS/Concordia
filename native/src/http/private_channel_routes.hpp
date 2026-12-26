// Domain: http-interface
// 報告用のプライベートチャンネルの口 (TS 版 src/api/private-channels.ts。計画の決定 65、P9)。
//   POST /v1/discord/private-channels      受け付けて Bot に作らせる (新規 202、同じ key は 200)。管理トークン
//   GET  /v1/discord/private-channels/:id  状態・チャンネル・URL。管理者か公開側でない loopback
// CONCORDIA_PRIVATE_ROOMS=1 でなければ 503。
#pragma once
#include "http/access.hpp"
#include "private_rooms/reports.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct PrivateChannelRouteDeps {
	private_rooms::ReportRooms* rooms = nullptr;
	std::function<std::optional<std::string>()> default_viewer;	//閲覧者を省いたときの管理者 (設定の mention user)
	std::function<void()> requested;	//作るのを待つ行が増えた
};
std::optional<lapilli::http::ServerResponse> handle_private_channels(const PrivateChannelRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
