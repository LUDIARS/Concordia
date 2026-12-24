// Domain: discord-chat-relay
// Discord チャット中継の Discord 面 (TS 版 src/discord/chat-relay-surface.ts・chat-relay-notice.ts と、
// bot.ts の messageCreate のうち中継に渡す部分の写し。spec/feature/discord-chat-relay.md §受信・§サービスの応答と
// Discord への投稿・§お知らせチャンネル、DCR-INV-02・05・08・13〜15)。
// TS 版は discord.js の Message を受けたが、C++ 版は Gateway の MESSAGE_CREATE の生の JSON から要る分だけを取り出す
// (discord.js と同じ読み方: 表示名は nick → global_name → username、時刻は snowflake の時刻、
//  システムメッセージは type が 0・19・20・23 以外、スレッドかどうかはチャンネルの種類 10〜12)。
// 受け持つと決めた発言は中継サービスへ渡し、返事を元の発言への reply として投稿する (メンションは展開しない)。
// ログには target 名と失敗種別・件数・status だけを出す (本文・発言者名・トークン・宛先は出さない、DCR-INV-09)。
#pragma once
#include "chat_relay/payload.hpp"
#include "chat_relay/routing.hpp"
#include "chat_relay/service.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chat_relay {

//Gateway の MESSAGE_CREATE のうち中継に使う部分
struct SurfaceMessage {
	std::string id;
	std::optional<std::string> guild_id;
	std::string channel_id;
	std::string content;
	std::optional<std::string> webhook_id;
	bool system = false;
	std::string author_id;
	bool author_bot = false;
	//member.nick ?? author.global_name ?? author.username (discord.js の member?.displayName ?? globalName ?? username)
	std::string author_display_name;
	std::vector<std::string> mention_ids;
	std::vector<NoticeEmbed> embeds;
	//epoch ミリ秒 (snowflake の時刻。discord.js の createdAt と同じ)
	std::int64_t created_ms = 0;
};

//MESSAGE_CREATE の d を読む。id・channel_id・author.id が無ければ nullopt
std::optional<SurfaceMessage> parse_message_create(const lapilli::Json& data);

//snowflake の時刻 (epoch ミリ秒)。読めなければ 0
std::int64_t snowflake_ms(std::string_view id);

//スレッド (チャンネルの種類 10・11・12) の親を覚える。Gateway の GUILD_CREATE・CHANNEL_*・THREAD_* から集め、
//知らないチャンネルは呼び出し側が REST で読んで remember する。糸をまたいで使える
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class ChannelPlaces {
public:
	explicit ChannelPlaces(std::string guild_id) : guild_id_(std::move(guild_id)) {}
	//決めたギルドのチャンネル・スレッドの知らせなら覚え直す
	void observe(const std::string& type, const lapilli::Json& data);
	//知っていれば (スレッドなら親、そうでなければ nullopt)、知らなければ nullopt
	std::optional<std::optional<std::string>> find(const std::string& channel_id) const;
	//Discord のチャンネルの JSON (type・parent_id) を覚える
	void remember(const lapilli::Json& channel);
	void forget(const std::string& channel_id);
	std::size_t size() const;

private:
	void remember_locked(const lapilli::Json& channel);
	std::string guild_id_;
	mutable std::mutex mutex_;
	std::map<std::string, std::optional<std::string>> parents_;
};

using Log = std::function<void(const std::string& line)>;

struct SurfaceDeps {
	RelayService* service = nullptr;
	//セッション中継 (Lictor relay) に割り当て済みのチャンネル・スレッドか (DCR-INV-02)。DB の誤りは投げてよい
	IsSessionChannel is_session_channel;
	//bot 自身のユーザ ID (mentionsBot・お知らせの判定)。READY 前は nullopt
	std::function<std::optional<std::string>()> bot_user_id;
	//発言のあったチャンネルがスレッドならその親
	std::function<std::optional<std::string>(const std::string& channel_id)> parent_of;
	//元の発言への reply を投稿する (メンションしない)。送れたら true
	std::function<bool(const std::string& channel_id, const std::string& message_id, const std::string& content)> post_reply;
	Log info;
	Log warn;
};

class Surface {
public:
	explicit Surface(SurfaceDeps deps);
	//1 つの発言を判定し、受け持つなら転送して返事を投稿する。呼び出し側は作業の列の糸で呼ぶ
	void handle(const SurfaceMessage& message);

private:
	bool is_notice(const SurfaceMessage& message) const;
	void relay_chat(const SurfaceMessage& message, const Route& route);
	void relay_notice(const SurfaceMessage& message, const Route& route);
	void log_line_push(const std::string& target, const line_webhook::NoticePushReport& report);
	SurfaceDeps deps_;
};

//元の発言への reply の本文 (allowed_mentions は空、返信先の人もメンションしない)
lapilli::Json reply_body(const std::string& message_id, const std::string& content);

} // namespace concordia::chat_relay
