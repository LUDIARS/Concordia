// Domain: ana-engine
// 運営の画面 (GET /ana の 1 枚)。HTML・CSS・素の JS をここに持ち、データは /v1/ana/… から読む。
// 受け取った値は全部文字として入れる (textContent)。外の資源は読まない。
#pragma once
#include "web/screen_bar.hpp"

#include <string>

namespace concordia::ana::surface {

//nonce は CSP の値と同じもの。screens は、上の帯に出す行き先
std::string workflow_html(const std::string& nonce, const web::Screens& screens, bool live);
std::string page_html(const std::string& nonce, const web::Screens& screens);

} // namespace concordia::ana::surface
