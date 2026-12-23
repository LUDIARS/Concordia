// Hub から見た GLab の Discord (TS 版 application/ports.ts の DiscordGateway、計画の決定 67)。テストでは偽物に差し替える。
// 失敗はどれも HubError。
// Thread-safety: 実装は thread-safe にする
#pragma once
#include "unity_hub/report.hpp"
#include "unity_hub/tokens.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

struct ChannelAccess {
	bool view = false;
	bool read_history = false;
	bool send = false;
	bool react = false;
};

struct OverseasNotice {
	std::optional<std::string> token_label;
	std::string user_id;
	std::optional<std::string> country;
	std::optional<std::string> masked_ip;
	std::string policy;
	bool blocked = false;
};

class GuildPort {
public:
	GuildPort() = default;
	virtual ~GuildPort() = default;
	GuildPort(const GuildPort&) = delete;
	GuildPort& operator=(const GuildPort&) = delete;

	virtual std::optional<Member> member(const std::string& user_id) = 0;	//抜けていれば nullopt
	virtual std::vector<Json> channels() = 0;	//{id, name, parentId, kind}。kind は text・announcement・thread・forum_post
	virtual std::optional<ChannelAccess> access(const std::string& user_id, const std::string& channel_id) = 0;	//GLab に無いチャンネルは nullopt
	//新しい順。{id, authorName, content, createdAt, attachments, replyTo?}
	virtual std::vector<Json> messages(const std::string& channel_id, const std::optional<std::string>& before, int limit) = 0;
	virtual std::string post_as(const Member& member, const std::string& channel_id, const std::string& content, const std::optional<std::string>& reply_to) = 0;
	virtual void react(const std::string& channel_id, const std::string& message_id, const std::string& emoji) = 0;
	virtual std::vector<LogLink> upload_logs(const std::string& title, const Member& reporter, const std::vector<LogFile>& files) = 0;
	virtual void notify_overseas(const OverseasNotice& notice) = 0;
};

} // namespace concordia::unity_hub
