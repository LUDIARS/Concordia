// Domain: worker-gate
// 管制が、公開の 443 から来るワーカーを受ける設定 (spec/feature/worker-gate.md 第 7 章)。3 つとも書いた時だけ開く。
//   CONCORDIA_WORKER_GATE_URL    ワーカーがつなぐ公開の URL (https://名前)。この名前の要求だけを受ける
//   CONCORDIA_WORKER_GATE_PORT   同じ機械の中 (127.0.0.1) で待ち受ける port。前に置く入り口だけがここへ渡す
//   CONCORDIA_WORKER_GATE_KEY    管制の署名の鍵 (Ed25519 の PEM)。秘匿値。読んだら環境から消す。替えたら、全部の機械で案内を貼り直す (concordia-worker setup)
//   ほかに CONCORDIA_SERVICE_LINK=1 (Cernere) と CONCORDIA_SESSION_RUNS=1 (台帳) と CONCORDIA_FEDERATION_LISTEN=1 (拠点の登録) が要る
#pragma once
#include "chain/link_config.hpp"
#include "worker_gate/wire.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace concordia::worker_gate {

struct GateConfig {
	GateUrl url;
	std::uint16_t port = 0;
	PrivateKey key;
};
//どれも無ければ nullopt。一部だけ・形が違うなら理由 (値は載せない)
std::expected<std::optional<GateConfig>, std::string> read_gate_config(const config::Env& env, const chain::SecretReader& take_secret);

} // namespace concordia::worker_gate
