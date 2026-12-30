// Domain: web-access
// 公開ホストの SSO 設定 (spec/feature/web-sso.md「設定」)。TS 版 src/web-sso/config.ts と同じ。
// CONCORDIA_WEB_PUBLIC_HOST が無ければ機能は無効 (nullopt)。有効にしたのに Cernere の情報が欠けていれば、
// 公開ホストを素通しで開けてしまわないよう起動を止める (WebSsoConfigError)。
#pragma once
#include "config/env.hpp"

#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::web_sso {

struct WebSsoConfig {
	//公開ホスト名 (小文字、ポート無し)
	std::string public_host;
	//Cernere の base URL (末尾の / は落とす)
	std::string cernere_url;
	std::string project_key;
	std::string client_id;
	std::string client_secret;
};

class WebSsoConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

std::optional<WebSsoConfig> read_web_sso_config(const config::Env& env);

} // namespace concordia::web_sso
