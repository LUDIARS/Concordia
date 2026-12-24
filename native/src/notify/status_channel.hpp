// Domain: service-status
// Discord のサービスの稼働のチャンネルを 1 分ごとに書き換える (TS 版 src/discord/service-status.ts の
// startServiceStatusDiscord と statusChannelPort)。本社は全体、子会社は選んだ分だけ (計画の決定 60)。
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
	const service_status::StatusStore& config;
	std::function<double()> now;
	std::function<void(const std::string&)> warn;
	std::optional<service_status::StatusSelection> selection{};	//子会社に見せる選び。無ければ本社の全体表示
};

//1 回分。出せなかったときは warn に書く (例外は外へ出さない)
void refresh_status_channel(const StatusChannelPorts& ports);

//見せる範囲の記録 (TS 版の scope と同じ JSON の形)
std::string status_scope(const std::optional<service_status::StatusProjection>& projection, const std::optional<service_status::StatusSelection>& selection = std::nullopt);

//子会社ごとの稼働の表。targets が挙げた子会社のうち、discord_config の sub:<id>::service_status_channel_id があるものだけ。
//チャンネルは作らない (TS 版が作った物か設定した物を使う)。Thread-safety: 1 本の糸からだけ呼ぶ
struct SubsidiaryStatusTarget {
	std::string subsidiary_id;
	std::string bot_token;	//復号した値。ログに出さない
};
class SubsidiaryStatusChannels {
public:
	struct Deps {
		std::function<std::vector<SubsidiaryStatusTarget>()> targets;
		std::function<DiscordRest(const std::string& token)> rest;
		service_status::StatusStore config;	//本社の discord_config
		std::function<service_status::StatusSnapshot()> read;
		std::function<std::string()> new_nonce;
		std::function<double()> now;
		std::function<void(const std::string&)> warn;
	};
	explicit SubsidiaryStatusChannels(Deps deps) : deps_(std::move(deps)) {}
	//1 回分。1 つの子会社の失敗で残りを止めない
	void refresh();

private:
	Deps deps_;
};

} // namespace concordia::notify
