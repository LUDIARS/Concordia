// Discord の REST (v10) でチャンネルへ 1 通送る、通知の最小の送り手 (計画の決定 28、P6a)。
// Gateway (WebSocket) にはつながない。受け口 (slash コマンド・人の投稿) は P6 の続き。
//   - allowed_mentions は parse を空にし、メンションするのは指定した利用者 1 人だけ (TS 版の allowedMentions: {parse: []} と同じ)
//   - 本文は 2000 文字 (コードポイント) に詰める
//   - 429 は retry_after が 5 秒以下なら 1 回だけ待って送り直す
// トークンはヘッダーにだけ載せ、ログ・例外の文言には出さない。
#pragma once
#include <lapilli/http/client.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::notify {

inline constexpr std::string_view kDiscordApiBase = "https://discord.com/api/v10";
inline constexpr std::size_t kDiscordContentMaxChars = 2000;

struct DiscordRestConfig {
	std::string api_base = std::string(kDiscordApiBase);
	std::string token;
};

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
using Sleep = std::function<void(std::chrono::milliseconds)>;

struct DiscordSendResult {
	bool ok = false;
	int status = 0;	//最後の応答の状態コード (送れなかったら 0)
	std::string error;	//送れなかった理由 (英語の 1 行、本文・トークンは含めない)
};

class DiscordRest {
public:
	DiscordRest(DiscordRestConfig config, Fetch fetch = {}, Sleep sleep = {});
	DiscordSendResult send_message(const std::string& channel_id, const std::string& content,
		const std::optional<std::string>& mention_user_id = std::nullopt) const;

private:
	DiscordRestConfig config_;
	Fetch fetch_;
	Sleep sleep_;
};

//Discord の ID (snowflake) の形か
bool is_snowflake(std::string_view text);

//催促を出す管制チャンネル。env だけで決める (TS 版の discord_config の値は P8 の設定画面と一緒に読む)
struct DiscordNotifyConfig {
	DiscordRestConfig rest;
	std::string control_channel_id;
};

//CONCORDIA_DISCORD_ENABLED=1 でなければ nullopt。1 なのにトークンか管制チャンネルが無い・形が違えば std::invalid_argument
std::optional<DiscordNotifyConfig> read_discord_notify_env(const std::function<std::optional<std::string>(const char*)>& env);

} // namespace concordia::notify
