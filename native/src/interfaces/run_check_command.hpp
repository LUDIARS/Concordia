// Domain: http-interface
// concordia-cli run-check: 保存した台帳の一覧と結果の写しから、本物で動かした 1 件を段ごとに検収する (spec/feature/session-run-acceptance.md)。
// ファイルを読むだけで、Cc にもクラウドにもつながない。鍵も読まない。
#pragma once
#include "interfaces/cli.hpp"

#include <string>
#include <vector>

namespace concordia::interfaces {

//args は run-check の後ろ。終わり方: 0 機械で見られる段は全部合格、1 不合格の段がある、2 使い方の誤り、4 判定できない段が残る
int run_run_check(const std::vector<std::string>& args, const CliDeps& deps);

} // namespace concordia::interfaces
