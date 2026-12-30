// Domain: chat-platforms
// Slack の設定を決める (TS 版 src/slack/types.ts の readSlackEnv と src/slack/config.ts の resolveSlackConfig の写し。計画の決定 35、P6e)。
//   - 出所は TS 版と同じ 2 つ: DB の slack_config (enabled・channel_id・bot_token_enc・app_token_enc) が優先、
//     無いキーは env (CONCORDIA_SLACK_ENABLED・CONCORDIA_SLACK_BOT_TOKEN・CONCORDIA_SLACK_APP_TOKEN・CONCORDIA_SLACK_CHANNEL_ID)
//   - DB の値は TS 版が secret-box (`enc:v1:...`) で暗号化して書いたもの。平文で残る値はそのまま読む
//     (TS 版は読むときに暗号化し直すが、C++ 版は slack_config に書かない)。復号できない値があれば起動しない (TS 版も投げる)
//   - C++ 版は env の CONCORDIA_SLACK_ENABLED=1 が無ければ点けない (DB に enabled=1 があっても。入れ替え P10 までの安全のため)。
//     DB の enabled が "0" なら TS 版と同じく点けない
//   - Socket Mode (`/concordia` に答える) は C++ 版だけの CONCORDIA_SLACK_SOCKET_MODE=1 のときだけ。同じアプリで TS 版と
//     両方が繋ぐと Slack は envelope をどちらか一方へ配るので、入れ替え (P10) までは本番で点けない
// トークンは値を返す先 (Authorization ヘッダー) にだけ使い、ログ・例外の文言には出さない。
#pragma once
#include "shared/secret_box.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::slack {

inline constexpr std::string_view kSlackApiBase = "https://slack.com/api";
inline constexpr const char* kEnableEnv = "CONCORDIA_SLACK_ENABLED";
inline constexpr const char* kSocketModeEnv = "CONCORDIA_SLACK_SOCKET_MODE";
inline constexpr const char* kApiBaseEnv = "CONCORDIA_SLACK_API_BASE";

//TS 版 slack/config.ts と同じキー
inline constexpr const char* kKeyEnabled = "enabled";
inline constexpr const char* kKeyChannel = "channel_id";
inline constexpr const char* kKeyBotToken = "bot_token_enc";
inline constexpr const char* kKeyAppToken = "app_token_enc";

class SlackConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using EnvLookup = std::function<std::optional<std::string>(const char*)>;

struct SlackConfig {
	std::string api_base = std::string(kSlackApiBase);
	std::string bot_token;	//xoxb- (chat.postMessage・auth.test)
	std::string app_token;	//xapp- (apps.connections.open)。Socket Mode のときだけ要る
	std::string channel_id;	//Hub のチャンネル (催促の写しと /concordia を受けるところ)
	bool socket_mode = false;
	//試験用の API の口 (http://127.0.0.1:<port>) のとき。Socket Mode の URL も ws://127.0.0.1 を受ける
	bool loopback = false;
};

//slack_config の生の値 (key → value、暗号化したまま)。表が無ければ空
std::map<std::string, std::string> read_slack_config_table(lapilli::sqlite::Database& db);

//DB の値を復号する。平文はそのまま。暗号文で box が無い・復号できなければ SlackConfigError (どのキーかだけを書く)
std::optional<std::string> decode_stored(const std::map<std::string, std::string>& stored, const char* key, const shared::SecretBox* box);

//Slack のチャンネル ID の形か (C / G で始まる英大文字と数字)
bool is_channel_id(std::string_view text);

//env と DB の値から決める。CONCORDIA_SLACK_ENABLED=1 でなければ、または DB の enabled が "0" なら nullopt。
//足りない・形が違えば SlackConfigError
std::optional<SlackConfig> resolve_slack_config(const EnvLookup& env, const std::map<std::string, std::string>& stored, const shared::SecretBox* box);

//本番の起動の形: CONCORDIA_SLACK_ENABLED=1 なら CONCORDIA_DB_PATH の slack_config を読み (鍵は CONCORDIA_SECRET_KEY か key_file)、
//resolve_slack_config に渡す。DB の開き方は main と同じ
std::optional<SlackConfig> load_slack_config(const EnvLookup& env, const std::optional<std::string>& db_path,
	const lapilli::sqlite::OpenOptions& db_options, const std::string& key_file);

} // namespace concordia::slack
