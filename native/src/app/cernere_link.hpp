// Domain: runtime-orchestration
// @spec Cernere への自動接続 / 設定
// 自動接続の部品を、設定から組み立てる。
#pragma once
#include "config/env.hpp"
#include "web_sso/cernere_link.hpp"
#include "web_sso/config.hpp"

#include <memory>

namespace concordia::app {

//要る設定 (DB と、秘密を暗号化する鍵) が無い・DB を開けないなら、理由を標準エラーに書いて nullptr
std::unique_ptr<web_sso::CernereLink> open_cernere_link(const config::Env& env, const web_sso::WebSsoConfig& config);

} // namespace concordia::app
