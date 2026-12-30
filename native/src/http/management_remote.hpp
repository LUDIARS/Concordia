// Domain: http-interface
// dots 専用の入口 (TS 版 src/management/remote-{config,listener}.ts と auth-failure-limiter.ts、CC-MGMT-07・08)。
// Cc 本体とは別のポートで、dots 向けの 7 操作だけを通す。ほかの道はすべて 404。既定は切。
//   - 認証の失敗は接続元ごとに 1 分 5 回まで。超えればその窓の間は 429
//   - 公開ホスト宛ての要求は Cloudflare Access の JWT を確かめられた物だけ通す (設定が無い間は全部断る)
// Thread-safety: ManagementRemote は 1 本の糸で作って止める。応答は中の糸で行う
#pragma once
#include "http/management_routes.hpp"
#include "management/cf_access.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct ManagementRemoteConfig {
	std::string host = "127.0.0.1";
	std::uint16_t port = 0;
	std::optional<std::string> public_host;
	std::optional<management::CfAccessConfig> access;	//public_host があるのに無ければ、公開側は全部断る
};
using EnvRead = std::function<std::optional<std::string>(const char*)>;
//CONCORDIA_MANAGEMENT_LISTEN=1 でなければ nullopt。値が不正なら std::invalid_argument。
//addresses はこの機械の IPv4 の一覧 (ホスト名が tailscale のときに 100.64.0.0/10 を探す)
std::optional<ManagementRemoteConfig> read_management_remote(const EnvRead& env, const std::function<std::vector<std::string>()>& addresses);
std::vector<std::string> local_ipv4_addresses();

class AuthFailureLimiter {
public:
	explicit AuthFailureLimiter(std::function<std::int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}
	bool limited(const std::string& remote);
	void failed(const std::string& remote);

private:
	struct Entry {
		int count = 0;
		std::int64_t since = 0;
	};
	void prune(std::int64_t now);
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, Entry> entries_;
};

//1 つの要求への答え
class ManagementRemoteApp {
public:
	ManagementRemoteApp(management::Service& service, ManagementRemoteConfig config, management::CfAccessVerifier::FetchKeys fetch_keys, std::function<std::int64_t()> now_ms);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request);

private:
	management::Service& service_;
	ManagementRemoteConfig config_;
	AuthFailureLimiter limiter_;
	std::unique_ptr<management::CfAccessVerifier> verifier_;
};

} // namespace concordia::http
