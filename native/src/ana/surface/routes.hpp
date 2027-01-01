// Domain: ana-engine
// 運営エンジンの HTTP: 画面 GET /ana と、口 /v1/ana/…。
//   読み   GET  /v1/ana/runs?limit=  /v1/ana/runs/:id  /v1/ana/decisions  /v1/ana/services  /v1/ana/flows?project=  /v1/ana/metrics?sinceHours=
//          GET  /v1/ana/control   管制ビュー: 子から届いた状態と判定の記録。全部のプロジェクトの operator だけ
//   操作   POST /v1/ana/runs  /v1/ana/runs/:id/{cancel,pause,resume,recheck,reauthenticate,again}  /v1/ana/decisions/:id
//               /v1/ana/works/:id/{transfer-receipt,rebase}
//   画面で作ったワークフロー /v1/ana/workflows… は workflow_routes.hpp
// 本人の決め方 (依頼窓口の「持ち主からの依頼」と同じ線引き):
//   - 公開ホストで Cernere の SSO を通った人は、その利用者 ID
//   - ソロで管理トークンを示した人は、持ち主 (CONCORDIA_OWNER_CR_USER_ID)
//   - ほかは本人と確かめられない人で、読むだけ (操作は 403)。何をしてよいかは設定の役割で決まる
// 公開側の要求には 404。設定の publicHost が true のときだけ、SSO を通った人に答える。
// 書込は application/json だけを受け、別のサイトの画面からの送信を断る。Cookie だけで動く SSO の人は、同じオリジンの画面からだけ。
// 失敗は {error: 機械名, message: 日本語}。
#pragma once
#include "ana/surface/runtime.hpp"
#include "config/mode.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <string_view>

namespace concordia::ana::surface {

//ここで答える道か (/ana・/v1/ana とその下)
bool owns(std::string_view path);
Person person_of(const config::ModeDecision& mode, const http::RequestContext& context);
lapilli::http::ServerResponse handle(Runtime& runtime, const config::ModeDecision& mode, const lapilli::http::ServerRequest& request, const http::RequestContext& context);
//運営の要求を runtime の作業の列で答え、ほかは next へそのまま渡す。runtime と access は、作った口より長く生きること
lapilli::http::Handler wrap(Runtime& runtime, config::ModeDecision mode, const http::Access& access, lapilli::http::Handler next);

} // namespace concordia::ana::surface
