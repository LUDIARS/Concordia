// Domain: team-discussion-conversation
// まとめを AI通知 へ出す (TS 版 src/discord/{team-discussion-delivery,team-discussion-daily-delivery,team-discussion-notice}.ts。計画の決定 71、P9-11)。
//   - 出す前に、元の相談面と AI通知 の両方が同じチームの物かを確かめる。メンションは鳴らさない
//   - 日 (JST 04:00 区切り) とチャンネルごとの投稿へ追記する。2000 文字ごとに分け、投稿には配信の鍵を付ける
//   - 送ったか分からない投稿は、AI通知 の履歴で配信の鍵を探してから続ける
// Thread-safety: NoticeDelivery は 1 本の糸から呼ぶ
#pragma once
#include "discussion/facilitator.hpp"
#include "teams/guild.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

//discord.js の escapeMarkdown (既定の設定)
std::string escape_markdown(const std::string& text);
//TS 版の chunkForDiscord。空なら空の並び
std::vector<std::string> chunk_for_discord(const std::string& text, std::size_t max = 2000);
Json notice_embed(const std::string& guild_id, const std::string& channel_id, const std::string& channel_name, const std::string& content, const std::optional<std::string>& day);
//日ごとの投稿を使わない分割の nonce
std::string part_nonce(const std::string& channel_id, const std::string& through, int part);
//日ごとの投稿の配信の鍵
std::string daily_marker(const DailyKey& key, std::int64_t generation);
//送っていないと言い切れる失敗 (4xx。408 は除く)
bool is_definite_rejection(const teams::DiscordError& error);

class NoticeDelivery {
public:
	NoticeDelivery(DiscussionStore& store, std::shared_ptr<const teams::Guild> guild, std::function<bool(const std::string&)> owns_team, std::function<std::int64_t()> now,
		const std::atomic<bool>* stopping)
		: store_(store), guild_(std::move(guild)), owns_team_(std::move(owns_team)), now_(std::move(now)), stopping_(stopping) {}

	std::optional<Receipt> deliver(const Delivery& job);

private:
	struct Place {
		teams::Channel surface;
		teams::Channel notice;
	};
	bool stopped() const { return stopping_ && *stopping_; }
	bool allowed(const Delivery& job, const Place& place);
	teams::Channel channel(const std::string& id, const char* unavailable, const char* unverified) const;
	std::optional<std::string> deliver_daily(const DailyKey& key, const Place& place, const Delivery& job, const Json& embed);
	std::optional<std::string> find_unacknowledged(const teams::Channel& notice, const std::string& marker, std::int64_t started_at);
	std::string send(const std::string& channel_id, const Json& embed, const std::string& nonce) const;

	DiscussionStore& store_;
	std::shared_ptr<const teams::Guild> guild_;
	std::function<bool(const std::string&)> owns_team_;
	std::function<std::int64_t()> now_;
	const std::atomic<bool>* stopping_;
};

} // namespace concordia::discussion
