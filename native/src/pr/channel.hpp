// Domain: governance
// Discord の PR キューのチャンネルの投稿 (TS 版 src/discord/pr-queue-channel.ts と bot.ts の refreshPrQueue の写し)。
//   - チャンネルは TS 版と同じ discord_config の pr_queue_channel_id (C++ 版はチャンネルを作らない。無ければ warn だけ)
//   - 投稿は 1 通を書き換える。覚えた投稿 (discord_config の pr_queue_status_message_id) を書き換えられなければ新しく出して覚え直す
//   - 担当は作成者のセッションのチャンネルへのリンク (TS 版の discord_session_channels の終わっていない行。表が無ければ付けない)
//   - メンションはしない (allowed_mentions の parse は空)
// 設定 (計画の決定 40): CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN (分。未設定・空・0 以下は回さない、ほかは 1 以上の整数に切り下げ。
// 数として読めなければ起動しない)。回すときは起動の 1 秒後に 1 回、PR の記録が変わったとき (取り込み・同期) にもすぐ書き直す。
#pragma once
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "pr/queue.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::pr {

inline constexpr const char* kPrQueueChannelKey = "pr_queue_channel_id";
inline constexpr const char* kPrQueueMessageKey = "pr_queue_status_message_id";

//CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN の分 (0 は回さない)。数として読めなければ std::invalid_argument
std::int64_t read_queue_refresh_minutes(const std::optional<std::string>& raw);

struct QueueChannelPorts {
	std::function<std::optional<std::string>(const std::string& key)> config_get;
	std::function<void(const std::string& key, const std::string& value)> config_set;
	//書き換えられたら true (消えていた・失敗は false)
	std::function<bool(const std::string& channel_id, const std::string& message_id, const std::string& content)> edit;
	//出した投稿の ID (失敗は nullopt)
	std::function<std::optional<std::string>(const std::string& channel_id, const std::string& content)> send;
};

//TS 版 upsertPrQueueChannelMessage。送れなければ false
bool upsert_queue_channel_message(const QueueChannelPorts& ports, const std::string& channel_id, const std::string& content);

//Discord の REST と discord_config の口
QueueChannelPorts discord_queue_channel_ports(const notify::DiscordRest& rest, notify::DiscordConfigRepository& config);

//discord_session_channels (TS 版の表) から終わっていないセッションのチャンネル。表が無ければ nullopt
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SessionChannels {
public:
	explicit SessionChannels(lapilli::sqlite::Database db);
	std::optional<std::string> channel_for(const std::string& session_id);

private:
	lapilli::sqlite::Database db_;
	std::mutex mutex_;
};

struct QueueChannelRefresh {
	PrRecordsRepository* repo = nullptr;
	QueueChannelPorts ports;
	std::function<std::optional<std::string>(const std::string& session_id)> channel_for;
	std::function<std::int64_t()> now_sec;
	std::function<void(const std::string&)> warn;
};

//1 回書き直す (チャンネルが決まっていなければ warn して何もしない)
void refresh_queue_channel(const QueueChannelRefresh& refresh);

} // namespace concordia::pr
