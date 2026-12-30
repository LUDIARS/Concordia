// Domain: discord-relay-health
// Discord の REST で送った物の、送り先ごとの成否 (計画の P9-16。TS 版 src/discord/relay-health/drop-recorder.ts の集計を、Cc 自身の送信に使う)。
// 台帳を持たない送信 (催促・配備の知らせ・稼働の表・PR の一覧など) の滞りは、ここだけが知っている。プロセスの中だけにあり、再起動で消える。
// 残すのはチャンネルの ID・時刻・HTTP の状態と Discord のエラーコードだけ。本文・トークン・応答の文は持たない。
// Thread-safety: thread-safe
#pragma once
#include "notify/discord_rest.hpp"
#include "relay_health/stall.hpp"

#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::relay_health {

struct DropCounts {
	std::string reason;	//send_failed・edit_failed
	std::int64_t count = 0;
	std::int64_t last_at = 0;	//epoch ms
	std::optional<std::string> last_detail;	//"http=400 code=50035"
};

inline constexpr std::size_t kMaxChannels = 500;
inline constexpr std::size_t kMaxFailedSends = 200;	//1 つのチャンネルで覚える失敗
inline constexpr std::int64_t kDropLogIntervalMs = 5 * 60 * 1000;	//同じチャンネルと理由の失敗をログへ出す間隔

//失敗の要約。応答が無ければ no_response
std::string failure_detail(int status, const std::optional<std::int64_t>& code);

class SendLog {
public:
	explicit SendLog(std::function<std::int64_t()> now_ms, std::function<void(const std::string&)> log = {}, std::size_t max_channels = kMaxChannels)
		: now_ms_(std::move(now_ms)), log_(std::move(log)), max_channels_(max_channels) {}

	//DiscordRestConfig::observe に渡す。チャンネルへの投稿・書き換え・スレッド作り以外は見ない
	void observe(const notify::DiscordCallNote& note);

	//1 つのチャンネルの、まだ届いていない送信と最後に届いた時刻
	struct Channel {
		std::string id;
		std::vector<ExpectedMessage> undelivered;
		std::optional<std::int64_t> last_delivered_ts;	//epoch 秒
	};
	std::vector<Channel> channels();
	std::vector<DropCounts> drops(const std::string& channel_id);
	std::vector<DropCounts> totals();

private:
	struct Row {
		std::string id;
		std::map<std::string, DropCounts> drops;
		std::map<std::string, std::int64_t> logged;	//理由 → ログへ出した時刻 (ms)
		std::vector<ExpectedMessage> failed_sends;
		std::map<std::string, ExpectedMessage> failed_edits;	//投稿の ID → 最初に失敗した時刻。同じ投稿の書き換えは 1 件に数える
		std::optional<std::int64_t> last_delivered_ts;
	};
	Row& touch(const std::string& channel_id);
	bool count(Row& row, const std::string& reason, const std::string& detail, std::int64_t now);

	std::function<std::int64_t()> now_ms_;
	std::function<void(const std::string&)> log_;
	std::size_t max_channels_;
	std::mutex mutex_;
	std::list<Row> rows_;	//最後に使った順 (古い物が先頭)
	std::map<std::string, std::list<Row>::iterator> index_;
	std::int64_t next_id_ = 0;
};

} // namespace concordia::relay_health
