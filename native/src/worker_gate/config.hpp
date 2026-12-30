// Domain: worker-gate
// 管制が、公開の 443 から来るワーカーを受ける設定 (spec/feature/worker-gate.md 第 7 章)。2 つとも書いた時だけ開く。
//   CONCORDIA_WORKER_GATE_URL    ワーカーがつなぐ公開の URL (https://名前)。この名前の要求だけを受ける
//   CONCORDIA_WORKER_GATE_PORT   同じ機械の中 (127.0.0.1) で待ち受ける port。前に置く入り口だけがここへ渡す
//   ほかに CONCORDIA_SESSION_RUNS=1 (台帳) と CONCORDIA_FEDERATION_LISTEN=1 (拠点の登録) が要る。トークンを出すには、画面の Cernere のログイン (web_sso/config.hpp) が要る
#pragma once
#include "config/env.hpp"
#include "worker_gate/wire.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>

namespace concordia::worker_gate {

struct GateConfig {
	GateUrl url;
	std::uint16_t port = 0;
};
//どちらも無ければ nullopt。片方だけ・形が違うなら理由
std::expected<std::optional<GateConfig>, std::string> read_gate_config(const config::Env& env);

} // namespace concordia::worker_gate
