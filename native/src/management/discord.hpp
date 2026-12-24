// Domain: management
// CDGD のマネジメントの人間向けカード (TS 版 src/discord/management.ts。計画の決定 63、P9)。
// 依頼の状態は Service が持ち、ここは「cdgd管理」チャンネルへの表示とボタンの受付だけを行う。
// Thread-safety: deliver は 1 本の糸から。press は別の糸でもよい
#pragma once
#include "management/service.hpp"
#include "notify/test_forum_interaction.hpp"
#include "teams/guild.hpp"

#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::management {

//{content, components, allowed_mentions}
Json management_card(const RequestCard& card);

struct CardButton {
	std::string request_id;
	std::string action;
};
std::optional<CardButton> parse_card_button(const std::string& custom_id);	//mgmt:<uuid>:<action>

struct DiscordCardsDeps {
	Service* service = nullptr;
	std::optional<teams::Guild> guild;
	std::function<std::optional<std::string>()> saved_channel;	//discord_config の management_channel_id
	std::function<void(const std::string&)> save_channel;
	std::function<bool(const std::string& user_id)> allowed;
	notify::ComponentResponder responder;
	std::function<void(const std::string&)> log;
};

class DiscordCards {
public:
	explicit DiscordCards(DiscordCardsDeps deps) : deps_(std::move(deps)) {}
	//新しい revision の依頼をカードに出す (3 秒ごと)。失敗は log に書き、次の回で出し直す
	void deliver();
	//自分のボタンなら答えて true
	bool press(const notify::ComponentInteraction& press);

private:
	std::string ensure_channel();
	void deliver_one(const std::string& channel_id, const RequestCard& card);

	DiscordCardsDeps deps_;
	std::mutex mutex_;
	std::string channel_id_;	//確かめた後のチャンネル
};

} // namespace concordia::management
