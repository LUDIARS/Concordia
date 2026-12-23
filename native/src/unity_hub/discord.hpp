// GuildPort の Discord での実装 (TS 版 adapters/discord-gateway.ts、計画の決定 67)。
//   - 読み書きは REST。サーバーの写し (役職・チャンネル・スレッド) と人は 1 分覚え、Gateway の変化の知らせで捨てる
//   - 投稿は webhook で本人の名前と絵を名乗る。webhook を使えない場所と返信は、Bot が「<表示名> (Unity): 」を付けて送る
//   - 非公開スレッドは、参加している人とスレッドの管理ができる人だけが読める
// Thread-safety: thread-safe
#pragma once
#include "notify/discord_gateway_session.hpp"
#include "notify/discord_rest.hpp"
#include "teams/guild.hpp"
#include "unity_hub/guild_port.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::unity_hub {

//GUILDS・GUILD_MEMBERS・GUILD_MESSAGES・MESSAGE_CONTENT
inline constexpr int kHubIntents = (1 << 0) | (1 << 1) | (1 << 9) | (1 << 15);

struct MessageEvent {
	std::string channel_id;
	Json message;	//GuildPort::messages の 1 件と同じ形
};

class DiscordGuild final : public GuildPort {
public:
	struct Options {
		std::string guild_id;
		std::optional<std::string> bug_report_channel_id;
		std::optional<std::string> notify_user_id;
		std::function<std::int64_t()> now_ms;
	};
	DiscordGuild(std::shared_ptr<const notify::DiscordRest> rest, Options options);

	std::optional<Member> member(const std::string& user_id) override;
	std::vector<Json> channels() override;
	std::optional<ChannelAccess> access(const std::string& user_id, const std::string& channel_id) override;
	std::vector<Json> messages(const std::string& channel_id, const std::optional<std::string>& before, int limit) override;
	std::string post_as(const Member& member, const std::string& channel_id, const std::string& content, const std::optional<std::string>& reply_to) override;
	void react(const std::string& channel_id, const std::string& message_id, const std::string& emoji) override;
	std::vector<LogLink> upload_logs(const std::string& title, const Member& reporter, const std::vector<LogFile>& files) override;
	void notify_overseas(const OverseasNotice& notice) override;

	//Gateway の知らせで写しを捨てる。GLab のほかの知らせは見ない。待たないので Gateway の糸から呼んでよい
	void observe(const notify::GatewayDispatch& event);
	[[nodiscard]] std::optional<MessageEvent> message_of(const notify::GatewayDispatch& event) const;
	[[nodiscard]] std::optional<std::string> departed_user(const notify::GatewayDispatch& event) const;

private:
	struct Snapshot {
		teams::GuildInfo info;
		std::vector<teams::Channel> channels;
		std::vector<teams::Channel> threads;
		std::int64_t at = 0;
		[[nodiscard]] const teams::Channel* find(const std::string& id) const;
	};
	template <class T>
	struct Known {
		T value;
		std::int64_t at = 0;
	};
	std::shared_ptr<const Snapshot> snapshot();
	std::optional<teams::Member> guild_member(const std::string& user_id);
	std::optional<teams::Channel> channel(const std::string& channel_id);	//人が書けるチャンネルとスレッドだけ
	teams::Channel require_channel(const std::string& channel_id);
	bool in_thread(const std::string& thread_id, const std::string& user_id);
	std::map<std::string, std::string> display_names();
	std::optional<std::string> post_by_webhook(const teams::Channel& channel, const Member& member, const std::string& content);
	std::string bot_user_id();
	Json call(const std::string& method, const std::string& path, const std::optional<Json>& body = std::nullopt, const std::string& reason = {}) const;
	[[nodiscard]] bool fresh(std::int64_t at, std::int64_t life_ms) const { return options_.now_ms() - at < life_ms; }

	std::shared_ptr<const notify::DiscordRest> rest_;
	teams::Guild guild_;
	Options options_;
	std::mutex fetching_;	//写しを同時に 1 つだけ読む
	std::mutex mutex_;	//下の覚え書き
	std::uint64_t changes_ = 0;	//知らせを受けた回数。読んでいる間に変わった物は覚えない
	std::shared_ptr<const Snapshot> snapshot_;
	std::map<std::string, Known<std::optional<teams::Member>>> members_;
	std::map<std::pair<std::string, std::string>, Known<bool>> thread_members_;
	Known<std::map<std::string, std::string>> names_;
	std::optional<std::string> bot_user_id_;
};

} // namespace concordia::unity_hub
