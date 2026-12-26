// Domain: service-hub
// Hub が読むサービスの一覧 (CONCORDIA_HUB_CONFIG が指す JSON ファイル)。
//   {
//     "intervalMs": 60000,            任意。既定 60 秒 (hub-status §5)
//     "timeoutMs": 5000,              任意。既定 5 秒
//     "services": [
//       { "code": "actio", "name": "Actio", "url": "http://127.0.0.1:8787", "tokenEnv": "CONCORDIA_HUB_TOKEN_ACTIO" }
//     ]
//   }
// 鍵はファイルに書かず、tokenEnv が指す env から起動時に取り出して消す。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::hub {

inline constexpr std::int64_t kDefaultIntervalMs = 60'000;
inline constexpr std::int64_t kDefaultTimeoutMs = 5'000;

struct HubServiceConfig {
	std::string code;
	std::string name;
	//サービスの基点 URL。口は <url>/v1/hub/status
	std::string base_url;
	std::optional<std::string> token_env;
	std::optional<std::string> token;
};

struct HubConfig {
	std::int64_t interval_ms = kDefaultIntervalMs;
	std::int64_t timeout_ms = kDefaultTimeoutMs;
	std::vector<HubServiceConfig> services;

	[[nodiscard]] const HubServiceConfig* find(std::string_view code) const;
	[[nodiscard]] std::string status_url(const HubServiceConfig& service) const;
};

class HubConfigError : public std::runtime_error {
public:
	explicit HubConfigError(const std::string& what) : std::runtime_error(what) {}
};

//鍵を取り出す口 (本番は take_secret_env。テストでは表)
using SecretTaker = std::function<std::optional<std::string>(std::string_view name)>;

//JSON から設定を作る。合わなければ HubConfigError
HubConfig parse_hub_config(const lapilli::Json& value, const SecretTaker& take_secret);

//ファイルを読んで設定を作る
HubConfig load_hub_config_file(const std::string& path, const SecretTaker& take_secret);

} // namespace concordia::hub
