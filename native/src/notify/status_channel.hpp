// Discord のサービスの稼働のチャンネルを 1 分ごとに書き換える (TS 版 src/discord/service-status.ts の
// startServiceStatusDiscord と statusChannelPort)。本社だけ (子会社の選び分けは移さない)。
//   - 観測が読めないときは「以前の稼働状態は未確認」に書き換え、見せる範囲の記録は前のまま残す
//   - 投稿は通知を鳴らさず、メンションもしない
//   - 送ったかどうか分からない投稿は、Bot 自身の最近の 100 通から nonce で探す
#pragma once
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "service_status/client.hpp"
#include "service_status/publisher.hpp"

#include <functional>
#include <memory>
#include <string>

namespace concordia::notify {

//Discord の 1 つのチャンネルを稼働の表の置き場にする
service_status::StatusChannelPort discord_status_port(const DiscordRest& rest, std::string channel_id);

//discord_config を台帳の置き場にする
service_status::StatusStore discord_status_store(DiscordConfigRepository& config);

struct StatusChannelPorts {
	std::function<service_status::StatusSnapshot()> read;	//失敗は例外
	service_status::StatusPublisher& publisher;
	DiscordConfigRepository& config;
	std::function<double()> now;
	std::function<void(const std::string&)> warn;
};

//1 回分。出せなかったときは warn に書く (例外は外へ出さない)
void refresh_status_channel(const StatusChannelPorts& ports);

//本社の見せる範囲の記録 (TS 版の scope と同じ JSON の形)
std::string headquarters_status_scope(const std::optional<service_status::StatusProjection>& projection);

} // namespace concordia::notify
