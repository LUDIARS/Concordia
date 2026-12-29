// Domain: workflow-loops
// GET /loops の画面 (spec/feature/workflow-loops.md 第 5 章)。データは入れず、中身は画面が GET /v1/loops から読む。React と TS は使わない。
// Thread-safety: 作った後は変わらない文字列を返す。
#pragma once
#include <string>

namespace concordia::loops {

const std::string& page();
//Content-Security-Policy。この画面のスクリプトだけを動かす
const std::string& page_policy();

} // namespace concordia::loops
