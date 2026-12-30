// Domain: chat-platforms
// Discord の Gateway に 1 本つなぎ続ける (Boost.Beast の WebSocket、TLS)。判断は GatewaySession に任せ、ここは I/O だけ。
//   - 自前の I/O の糸 1 本で持つ。dispatch はその糸の上で呼ぶので、受け手は重い仕事をしない (作業の列へ回す)
//   - READY まで行かずに切れたら、待ちを 1 秒から 60 秒まで倍にして繋ぎ直す
//   - 認証の誤りなど直らない閉じ方では繋ぎ直さず、warn に書いて止まる
// TS 版は discord.js の Client (gateway-pool.ts) に任せていた (計画の決定 30)。
#pragma once
#include "notify/discord_gateway_session.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::notify {

inline constexpr std::string_view kDiscordGatewayUrl = "wss://gateway.discord.gg/?v=10&encoding=json";

struct DiscordGatewayOptions {
	std::string url = std::string(kDiscordGatewayUrl);	//テストでは ws://127.0.0.1:<port>/ も使える
	std::string token;
	int intents = kDiscordDefaultIntents;
	std::chrono::milliseconds connect_timeout{15000};
	std::function<void(const GatewayDispatch&)> on_dispatch;
	//READY のたび (application の ID を渡す。I/O の糸の上で呼ぶ)
	std::function<void(const std::string& application_id)> on_ready;
	std::function<void(const std::string&)> warn;
	std::function<double()> jitter;	//0〜1。無ければ乱数
};

class DiscordGateway {
public:
	explicit DiscordGateway(DiscordGatewayOptions options);
	~DiscordGateway();
	DiscordGateway(const DiscordGateway&) = delete;
	DiscordGateway& operator=(const DiscordGateway&) = delete;

	void start();
	//接続を閉じ、糸を止める (戻ったら dispatch はもう来ない)
	void stop();
	//READY を受けた後の Bot の利用者 ID と application の ID
	[[nodiscard]] std::optional<std::string> application_id() const;
	[[nodiscard]] std::optional<std::string> bot_user_id() const;
	[[nodiscard]] bool ready() const;

	struct Impl;

private:
	std::unique_ptr<Impl> impl_;
};

//Gateway の URL として使えるか (wss://、または試験用の ws://127.0.0.1)
bool usable_gateway_url(const std::string& url);

} // namespace concordia::notify
