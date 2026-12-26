// Domain: management
// Cloudflare Access の application token (Cf-Access-Jwt-Assertion) の検証 (TS 版 src/management/cf-access.ts、CC-MGMT-08)。
// チームの公開鍵 (JWKS) で RS256 の署名と iss・aud・exp・nbf を確かめる。鍵は 10 分持ち、知らない鍵なら 1 分おきに取り直す。
// Thread-safety: thread-safe (mutex を持ったまま鍵を取りに行く。1 回 5 秒まで)
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::management {

struct CfAccessConfig {
	std::string team_domain;	//https://<team>.cloudflareaccess.com
	std::string audience;
};
//両方そろって初めて有効 (両方無ければ nullopt)。片方だけ・形の違う値は std::invalid_argument
std::optional<CfAccessConfig> parse_cf_access(const std::string& team_domain, const std::string& audience);

class CfAccessVerifier {
public:
	//fetch_keys は JWKS の本文を返す。失敗は例外
	using FetchKeys = std::function<lapilli::Json(const std::string& url)>;
	CfAccessVerifier(CfAccessConfig config, FetchKeys fetch_keys, std::function<std::int64_t()> now_ms);
	//検証できたか。鍵を取れないのも拒否として扱い、投げない
	bool verify(std::string_view assertion);

private:
	void refresh();
	const lapilli::Json* key_for(const std::string& kid);

	CfAccessConfig config_;
	FetchKeys fetch_keys_;
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, lapilli::Json> keys_;
	std::optional<std::int64_t> fetched_at_;
};

} // namespace concordia::management
