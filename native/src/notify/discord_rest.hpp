// Domain: chat-platforms
// Discord の REST (v10) でチャンネルへ 1 通送る、通知の最小の送り手 (計画の決定 28、P6a)。
// Gateway (WebSocket) にはつながない。受け口 (slash コマンド・人の投稿) は P6 の続き。
// サービスの稼働の表 (P6b) のために、通知を鳴らさない送信 (nonce 付き)・書き換え・削除・最近の投稿の読み取りも持つ。
//   - allowed_mentions は parse を空にし、メンションするのは指定した利用者 1 人だけ (TS 版の allowedMentions: {parse: []} と同じ)
//   - 本文は 2000 文字 (コードポイント) に詰める
//   - 429 は retry_after が 5 秒以下なら 1 回だけ待って送り直す
// トークンはヘッダーにだけ載せ、ログ・例外の文言には出さない。
#pragma once
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <vector>

#include <functional>
#include <optional>
#include <string>

namespace concordia::notify {

inline constexpr std::string_view kDiscordApiBase = "https://discord.com/api/v10";
inline constexpr std::size_t kDiscordContentMaxChars = 2000;
//MessageFlags.SuppressNotifications
inline constexpr int kDiscordSuppressNotifications = 1 << 12;
//Discord の JSON エラーの code: Unknown Message (消えた投稿)
inline constexpr std::int64_t kDiscordUnknownMessage = 10008;

//REST の 1 回の呼び出しの結果。配達の点検 (relay_health/) に渡す。本文とトークンは載せない
struct DiscordCallNote {
	std::string method;
	std::string path;	//"/channels/.." (クエリ付き)
	bool ok = false;
	int status = 0;	//応答が無ければ 0
	std::optional<std::int64_t> code;	//Discord の JSON エラーの code
};

struct DiscordRestConfig {
	std::string api_base = std::string(kDiscordApiBase);
	std::string token;
	std::function<void(const DiscordCallNote&)> observe = {};	//呼び出しが終わるたびに呼ぶ (任意)
};

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
using Sleep = std::function<void(std::chrono::milliseconds)>;

struct DiscordSendResult {
	bool ok = false;
	int status = 0;	//最後の応答の状態コード (送れなかったら 0)
	std::string error;	//送れなかった理由 (英語の 1 行、本文・トークンは含めない)
};

struct DiscordCallResult {
	bool ok = false;
	int status = 0;
	std::string error;
	std::optional<lapilli::Json> body;	//2xx の応答の本文 (JSON のとき)
	std::optional<std::int64_t> code;	//2xx 以外の応答の Discord の code
};

struct DiscordMessageResult {
	bool ok = false;
	int status = 0;
	std::string error;
	std::optional<std::string> id;	//送れた投稿の ID
};

enum class DiscordEditOutcome { edited, gone, failed };

struct DiscordEditResult {
	DiscordEditOutcome outcome = DiscordEditOutcome::failed;
	int status = 0;
	std::string error;
};

class DiscordRest {
public:
	DiscordRest(DiscordRestConfig config, Fetch fetch = {}, Sleep sleep = {});
	DiscordSendResult send_message(const std::string& channel_id, const std::string& content,
		const std::optional<std::string>& mention_user_id = std::nullopt) const;
	//通知を鳴らさず、メンションもしない送信。nonce は enforce_nonce で送る (TS 版 statusChannelPort.send)
	DiscordMessageResult send_quiet(const std::string& channel_id, const std::string& content, const std::string& nonce) const;
	//消えていたら gone (Unknown Message)
	DiscordEditResult edit_message(const std::string& channel_id, const std::string& message_id, const std::string& content) const;
	//消えていても成功にする
	DiscordSendResult delete_message(const std::string& channel_id, const std::string& message_id) const;
	//最近の投稿 (新しい順、limit は 1〜100)。読めなければ nullopt
	std::optional<std::vector<lapilli::Json>> recent_messages(const std::string& channel_id, int limit) const;
	//Bot 自身の利用者 ID
	std::optional<std::string> current_user_id() const;
	//path は api_base の後ろ ("/channels/..")。429 は send_message と同じく 1 回だけ待つ
	//audit_reason はサーバーの監査ログに残る理由
	DiscordCallResult call(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& body,
		const std::string& audit_reason = {}) const;
	//添付付き (multipart/form-data。payload_json と files[n])。429 は call と同じ
	DiscordCallResult call_multipart(const std::string& method, const std::string& path, const lapilli::Json& payload,
		std::vector<lapilli::http::FormPart> files) const;
	//Discord の添付 (cdn.discordapp.com / media.discordapp.net の https) を読む。読めなければ投げる (URL は文言に出さない)
	std::string read_attachment(const std::string& url) const;

private:
	DiscordCallResult perform(const std::string& method, const std::string& path, lapilli::http::ClientRequest request) const;
	DiscordCallResult exchange(const std::string& method, const std::string& path, lapilli::http::ClientRequest request) const;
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
	//サービスの稼働の表を置くチャンネル (CONCORDIA_DISCORD_STATUS_CHANNEL_ID、任意)
	std::optional<std::string> status_channel_id;
	//Gateway につなぎ slash コマンドに答える (CONCORDIA_DISCORD_GATEWAY=1)。同じ Bot のトークンで TS 版も動いていると
	//両方が答えてしまうので、入れ替え (P10) までは明示したときだけ
	bool gateway = false;
	std::string gateway_url;	//CONCORDIA_DISCORD_GATEWAY_URL (試験用。既定は Discord の wss)
	std::optional<std::string> guild_id;	//CONCORDIA_DISCORD_GUILD_ID (Gateway のとき要る)
	bool register_commands = false;	//CONCORDIA_DISCORD_REGISTER_COMMANDS=1 (ギルドのコマンドを丸ごと置き換える)
};

//CONCORDIA_DISCORD_ENABLED=1 でなければ nullopt。1 なのにトークンか管制チャンネルが無い・形が違えば std::invalid_argument
std::optional<DiscordNotifyConfig> read_discord_notify_env(const std::function<std::optional<std::string>(const char*)>& env);

} // namespace concordia::notify
