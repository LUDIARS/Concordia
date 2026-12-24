// Domain: http-interface
// CLI と MCP が Cc の口を呼ぶ側。設定は env から読み、鍵はヘッダーにだけ載せる (答え・ログ・誤りの文には出さない)。
// Thread-safety: fetch が thread-safe なら複数の糸から呼べる。
#pragma once
#include "config/env.hpp"
#include "interfaces/catalog.hpp"

#include <lapilli/http/client.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::interfaces {

struct RemoteConfig {
	std::string base_url;
	std::string client_token;	//空なら付けない (同じ機械からの読むだけの操作は鍵が無くても通る)
};
//CONCORDIA_BASE_URL・CONCORDIA_CLIENT_TOKEN
RemoteConfig read_remote_config(const config::Env& env);

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

struct Answer {
	int status = 0;	//0 は届かなかった・結果が分からない
	bool ok = false;
	bool unknown = false;	//書く操作が、送った後に答えを失った。仕事は続いているかもしれないので、送り直す前に一覧で確かめる
	Json body;
};

//admin_token を渡すと、クライアントの鍵の代わりに管理トークンで呼ぶ
Answer send(const RemoteConfig& config, const Fetch& fetch, const Call& call, const std::optional<std::string>& admin_token = std::nullopt);

} // namespace concordia::interfaces
