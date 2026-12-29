// Domain: service-chain
// 管制とワーカー用 Cc をつなぐ設定 (spec/feature/session-run-relay.md)。
// 管制 (CONCORDIA_ROLE=control):
//   CONCORDIA_WORKER_LISTEN                 必須。待ち受ける `<番地>:<port>`。番地は loopback か Tailscale の数字の番地だけ
//   CONCORDIA_WORKERS                       必須。JSON の配列 [{"service":"concordia-worker-…","sites":["拠点の ID", …]}]
//   ほかに CONCORDIA_SERVICE_LINK=1 と CONCORDIA_SESSION_RUNS=1 が要る
// ワーカー (CONCORDIA_ROLE=worker):
//   CONCORDIA_WORKER_NAME                   必須。Cernere の登録の名前 (concordia-worker-…)
//   CONCORDIA_WORKER_CONTROL_URL            必須。管制の居場所 (wss://…)
//   CONCORDIA_WORKER_EXCHANGE_CREDENTIAL    必須。この環境の起動先の、交換用の資格。秘匿値。読んだら環境から消す
//   CONCORDIA_SERVICE_LINK_KEY、CONCORDIA_CERNERE_CLIENT_ID・_SECRET、CONCORDIA_SERVICE_LINK_CERNERE_KEYS・_CERNERE_URL   link_config.hpp と同じ
#pragma once
#include "chain/link_config.hpp"
#include "config/role.hpp"

#include <expected>
#include <string>

namespace concordia::chain {

struct WorkerListen {
	RemotePlace place;
	WorkerSites workers;
};
//role が control でなければ空。control でないのに設定があれば断る。守れないときは理由
std::expected<std::optional<WorkerListen>, std::string> read_worker_listen(const config::Env& env, config::Role role);

struct WorkerConfig {
	LinkConfig link;	//own_service がワーカーの名前
	PeerPlace control;
	std::string exchange_credential;	//秘匿値
};
std::expected<WorkerConfig, std::string> read_worker_config(const config::Env& env, const SecretReader& take_secret);

} // namespace concordia::chain
