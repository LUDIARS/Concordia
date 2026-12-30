// Domain: discord-chat-relay
// Discord チャット中継を起動の形にまとめる (TS 版 src/discord-chat-relay/runtime.ts と、src/discord/bot.ts のうち
// 中継面を組み立てて messageCreate を渡す部分・src/bootstrap/core.ts の discordChatRelay にあたる部分)。
// env CONCORDIA_DISCORD_CHAT_RELAY=1 のときだけ立てる (既定は無効)。Gateway (CONCORDIA_DISCORD_GATEWAY=1) と、
// TS 版と同じ DB (CONCORDIA_DB_PATH) の schema_meta (転送先の登録 `services.discord_chat_relay_targets`・中継トークン、
// お知らせの push に使う LINE の登録と秘密値)・line_talk_links・discord_session_channels (読むだけ) を、
// TS 版と同じ鍵 (CONCORDIA_SECRET_KEY か ./concordia.secret.key。C++ 版は鍵を作らない) で使う。
// Gateway の糸では MESSAGE_CREATE を読んで決めたギルドのものだけを作業の列へ積み、転送 (最大 5 秒) と投稿は作業の列で行う。
// チャンネル・スレッドの知らせ (GUILD_CREATE・CHANNEL_*・THREAD_*) は Gateway の糸でスレッドの親を覚えるだけ。
#pragma once
#include "chat_relay/service.hpp"
#include "chat_relay/surface.hpp"
#include "chat_relay/targets.hpp"
#include "http/slow_lane.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"
#include "notify/discord_gateway_session.hpp"
#include "notify/discord_rest.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::chat_relay {

inline constexpr const char* kEnableEnv = "CONCORDIA_DISCORD_CHAT_RELAY";
//GUILDS・GUILD_MESSAGES・MESSAGE_CONTENT (人の発言の本文を読むのに要る。MESSAGE_CONTENT は特権 intent)
inline constexpr int kChatRelayIntents = notify::kDiscordDefaultIntents | (1 << 9) | (1 << 15);

class ChatRelayConfigError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using EnvLookup = std::function<std::optional<std::string>(const char* name)>;

//CONCORDIA_DISCORD_CHAT_RELAY=1 か
bool chat_relay_requested(const EnvLookup& env);

//セッション中継 (Lictor relay) に割り当て済みのチャンネル (TS 版 discord_session_channels。C++ 版は書かない)。
//表が無ければ割り当て無し。DB の誤りは投げる
class SessionChannels {
public:
	virtual ~SessionChannels() = default;
	virtual bool contains(const std::string& channel_id) = 0;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SqliteSessionChannels final : public SessionChannels {
public:
	explicit SqliteSessionChannels(lapilli::sqlite::Database db) : db_(std::move(db)) {}
	bool contains(const std::string& channel_id) override;

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

struct RuntimeParts {
	std::unique_ptr<line_webhook::SettingsStore> settings;
	std::unique_ptr<line_webhook::TalkLinkStore> talk_links;
	std::unique_ptr<SessionChannels> session_channels;
	//決めたギルド (CONCORDIA_DISCORD_GUILD_ID)
	std::string guild_id;
	//LINE の API の場所 (お知らせの push)
	std::string line_api_base;
	//テストでは差し替える (無ければ relay_http / make_push_sender)
	line_webhook::RelayFn send;
	line_webhook::PushSender send_push;
};

//Thread-safety: thread-safe (HTTP・Gateway・作業の列の糸から呼べる)。例外は stop で、持ち主の 1 本の糸から呼ぶ。再入: bot_user_id と作業の列の仕事から set_bot_user_id と stop を呼ばない
class Runtime {
public:
	Runtime(RuntimeParts parts, const notify::DiscordRest& rest, Log log);
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;
	~Runtime();

	line_webhook::SettingsStore& settings() { return *settings_; }
	//転送先の登録 (要求ごとに読む。読めなければ無し)
	std::vector<Target> targets();
	//Bot 自身の利用者 ID (Gateway の READY で分かる)。start の前に渡す
	void set_bot_user_id(std::function<std::optional<std::string>()> bot_user_id);
	//Gateway の糸から呼ぶ。MESSAGE_CREATE は作業の列へ積む
	void on_dispatch(const notify::GatewayDispatch& dispatch);
	//作業の列を止める (積んだ仕事は終わらせてから)
	void stop();

private:
	std::optional<std::string> parent_of(const std::string& channel_id);

	std::unique_ptr<line_webhook::SettingsStore> settings_;
	std::unique_ptr<line_webhook::TalkLinkStore> talk_links_;
	std::unique_ptr<SessionChannels> session_channels_;
	std::string guild_id_;
	const notify::DiscordRest& rest_;
	Log log_;
	std::mutex bot_mutex_;
	std::function<std::optional<std::string>()> bot_user_id_;
	ChannelPlaces places_;
	std::unique_ptr<RelayService> service_;
	std::unique_ptr<Surface> surface_;
	http::SlowLane lane_;
};

//env を読んで組み立てる。無効なら nullptr。必要なもの (Gateway・DB・鍵) が欠ければ ChatRelayConfigError
//gateway_on は CONCORDIA_DISCORD_GATEWAY=1 (と CONCORDIA_DISCORD_ENABLED=1) が通ったか
std::unique_ptr<Runtime> create_runtime(const EnvLookup& env, Log log, const std::string& key_file, bool gateway_on,
	const std::optional<std::string>& guild_id, const notify::DiscordRest* rest);

} // namespace concordia::chat_relay
