// Domain: http-interface
// concordia-cli worker-token: ワーカーに渡すトークンを端末から頼み、管理者が画面で許したら受け取る (spec/feature/worker-gate.md 第 3 章)。
//   worker-token issue --worker <名前> --sites <拠点,…> [--days 90]
//   worker-token rotate --worker <名前> [--days 90]
//   worker-token revoke --worker <名前>
// トークンだけを標準出力に 1 行で書く (値を入れる道具へそのまま渡せる)。ほかの文は標準エラーに書く。
#pragma once
#include "interfaces/cli.hpp"

#include <string>
#include <vector>

namespace concordia::interfaces {

//args は worker-token の後ろ。終わり方は run_cli と同じ
int run_worker_token(const std::vector<std::string>& args, const CliDeps& deps);

} // namespace concordia::interfaces
