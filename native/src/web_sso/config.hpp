// Domain: web-access
// 公開ホストの SSO 設定 (spec/feature/web-sso.md「設定」)。TS 版 src/web-sso/config.ts と同じ。
// CONCORDIA_WEB_PUBLIC_HOST が無ければ機能は無効 (nullopt)。Cernere の資格情報を 1 つも書いていなければ、
// 管理者のログインで自動につなぐ (spec/feature/cernere-link.md)。URL が無い、資格情報が途中まで、なら、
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
	//資格情報を手で置かない。上の 3 つは空で、つながった後の値は CernereLink が持つ
	bool auto_link = false;
};

class WebSsoConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

std::optional<WebSsoConfig> read_web_sso_config(const config::Env& env);

} // namespace concordia::web_sso
