// Domain: http-interface
// 起動の提案の口 (TS 版 src/api/{launch-proposals,owner-tickets,owner-device-keys,desk-agent-intake}.ts。計画の決定 70、P9-8)。
//   GET /v1/launch-proposals[/targets]・POST /v1/launch-proposals/:id/{run|dismiss}  提案の一覧と、実行・見送り
//   GET /v1/owner-tickets  本人の券の一覧 (券を作る口は無い)
//   GET|POST /v1/owner-device-keys・POST /v1/owner-device-keys/:id/revoke  ウィジェットの端末の鍵
//   POST /v1/instructions/desk-requests  出し手 (dots・duet・muse・grok・gemini) の依頼を、持ち主の確認待ちの提案として受ける
// 上の 3 つは読むのにも管理トークンが要る。最後の 1 つは転送されていない loopback だけ (公開側の指令ブリッジは写していない)。
// 書くのは CONCORDIA_LAUNCH_PROPOSALS=1 のときだけ。
#pragma once
#include "http/access.hpp"
#include "proposals/device_keys.hpp"
#include "proposals/service.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct ProposalRouteDeps {
	bool write_enabled = false;
	proposals::Service* service = nullptr;	//DB が無ければ空 (503)
	proposals::DeviceKeys* device_keys = nullptr;
};

std::optional<lapilli::http::ServerResponse> handle_proposals(const ProposalRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

//cloudflared などを通らない、localhost 宛ての loopback か
bool is_direct_loopback(const lapilli::http::ServerRequest& request, const RequestContext& context);
//run を呼び、ProposalError はその status と本文、ほかの失敗は 503 {"error": unavailable} にする。no-store を付ける
lapilli::http::ServerResponse answer_proposals(std::string_view unavailable, const std::function<lapilli::http::ServerResponse()>& run);
//?limit= と ?offset= (TS 版 clampListLimit・clampListOffset)
std::int64_t list_limit(const std::optional<std::string>& raw);
std::int64_t list_offset(const std::optional<std::string>& raw);
//?state= と ?kind=。知らない値は ProposalError (400)
void read_proposal_filters(const lapilli::http::ServerRequest& request, proposals::ListQuery& query);

} // namespace concordia::http
