// Domain: service-chain
// 管制の Cc が、別の PC のワーカー用 Cc (concordia-worker) から取り次ぎを受ける設定 (spec/feature/session-run-relay.md)。どちらも無ければ受けない。
//   CONCORDIA_WORKER_LISTEN     待ち受ける `<番地>:<port>`。番地は loopback か Tailscale の数字の番地だけ
//   CONCORDIA_WORKERS           受けてよいワーカーと任せる拠点。JSON の配列 [{"service":"concordia-worker-…","sites":["拠点の ID", …]}]
//   ほかに CONCORDIA_SERVICE_LINK=1 と CONCORDIA_SESSION_RUNS=1 が要る
#pragma once
#include "chain/link_config.hpp"

#include <expected>
#include <optional>
#include <string>

namespace concordia::chain {

struct WorkerListen {
	RemotePlace place;
	WorkerSites workers;
};
//片方だけの設定と、形の違う設定は、理由を返す
std::expected<std::optional<WorkerListen>, std::string> read_worker_listen(const config::Env& env);

} // namespace concordia::chain
