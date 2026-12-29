// Domain: runtime-orchestration
// ワーカー用 Cc の入口 (CONCORDIA_ROLE=worker、spec/feature/session-run-relay.md)。main が、ほかの物を何も開く前に呼ぶ。
// 開くのは、管制への 1 本の接続と、同じ PC のサービスに出す loopback の口だけ。DB・画面・Bot・AI は持たない。
#pragma once
#include "config/env.hpp"

//プロセスの終了コード。SIGINT・SIGTERM で終わる
int run_worker(const concordia::config::Env& env);
