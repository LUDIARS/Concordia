// Domain: http-interface
// 費用の画面が呼ぶ /v1/cost/* (計画の §9)。形は TS 版と同じで、中身は全員の Nexus の報告の集計に置き換えた。
//   GET /v1/cost/overview               今日と直近 7 日 (日本時間) の拠点ごとのトークン数、Cc 自身の AI、動いている走行
//   GET /v1/cost/timeseries?since&bucket  使用量の折れ線
//   GET /v1/cost/limit-timeseries・/v1/cost/limits/latest  残量。Cc は集めないので、TS 版の「未計測」の形を返す
// 見せるのは、管理者に全拠点、持ち主に自分の拠点だけ。それ以外の人の合計には、他人の分を混ぜずに空を返す。
// ほかの /v1/cost/* (単発の呼び出しの記録) は写さない (http/not_ported_routes)。
// Thread-safety: 状態を持たない (UsageViewDeps に任せる)。
#pragma once
#include "http/access.hpp"
#include "nexus/usage_view.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

//path が上の口なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_cost(const nexus::UsageViewDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
