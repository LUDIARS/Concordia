// Domain: http-interface
// クラウドのセッションで 1 回だけ動かす台帳の口 (spec/feature/session-runs.md 第 7〜9 章)。
//   GET  /v1/session-runs/ledger                    いまの世代と、止まっているか
//   POST /v1/session-runs                           要求を出す。この機械の中のサービスか、管理トークン
//   GET  /v1/session-runs/requests/:id              要求 1 件
//   POST /v1/session-runs/requests/:id/cancel       取り消す
//   POST /v1/session-runs/attempts/{claim|report|finish}  ランナー。公開側からはまだ受けない
//   GET  /v1/nexus/session-runs                     起動役が起動してよい予約 (拠点のトークン)
//   POST /v1/nexus/session-runs/{launch|receipt}    起動の直前の確かめと、起動口の返事
//   GET  /v1/admin/session-runs                     全部のまとめ。管理者か公開側でない loopback
//   POST /v1/admin/session-runs/…                   登録・停止・unknown の片付け・再開。人の証明 (管理トークン)
// CONCORDIA_SESSION_RUNS=1 でなければ、どれも 503 session_runs_disabled。
// Thread-safety: 状態を持たない (Ledger と SitesRepo が守る)。
#pragma once
#include "federation/sites_repo.hpp"
#include "http/access.hpp"
#include "session_runs/ledger.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::http {

//提供元の通信の出口が claim に付ける、起動先ごとの交換用の資格
inline constexpr std::string_view kExchangeCredentialHeader = "x-concordia-exchange-credential";

struct SessionRunRouteDeps {
	session_runs::Ledger* ledger = nullptr;	//無ければ 503
	federation::SitesRepo* sites = nullptr;	//無ければ起動役の口は 503 nexus_unavailable
	std::function<lapilli::json::Json()> workers;	//つないでくるワーカー用 Cc の一覧 (CONCORDIA_WORKER_LISTEN のときだけ)
	std::function<void(const std::string&)> log;	//台帳を使えないときの記録 (鍵や本文は渡さない)
};

//authorization の Bearer の値。無い・形が違えば空
std::optional<std::string> bearer_key(const lapilli::http::ServerRequest& request);

std::optional<lapilli::http::ServerResponse> handle_session_runs(const SessionRunRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
