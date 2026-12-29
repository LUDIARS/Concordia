// Domain: ana-engine
// 運営の画面 (GET /ana の 1 枚)。HTML・CSS・素の JS をここに持ち、データは /v1/ana/… から読む。
// 受け取った値は全部文字として入れる (textContent)。外の資源は読まない。
#pragma once
#include <string>

namespace concordia::ana::surface {

//nonce は CSP の値と同じもの
std::string workflow_html(const std::string& nonce);
std::string page_html(const std::string& nonce);

} // namespace concordia::ana::surface
