// Domain: knowledge-flow
// 予約した返信をスレッドへ届け、採用した記事を Memoria に登録する (TS 版 src/knowledge-flow/{thread-delivery,memoria-publication}.ts と
// src/discord/knowledge-flow.ts の配達。計画の決定 71、P9-13)
//   - 送る前に sending と書き、届いたか分からない返信は unknown のまま送り直さない。断られた物は failed (画面から送り直せる)
//   - Memoria は登録の鍵への PUT なので、同じ鍵で送り直しても 1 件にしかならない
// Thread-safety: 関数だけ (外の応答を待つので、専用の糸から呼ぶ)
#pragma once
#include "knowledge/store.hpp"
#include "notify/discord_rest.hpp"
#include "slack/web_api.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::knowledge {

struct Notice {
	std::string id;
	std::string channel;
	std::string thread;
	std::string text;
};
enum class Sent {
	sent,
	later,	//届いていない。60 秒後にもう一度
	failed,	//断られた。人が直してから送り直す
	unknown,	//届いたか分からない。送り直さない
};
//送る返信を 1 通だけ送る。discord_guild があれば Discord のそのサーバーの分、無ければ Slack の分。送る物があれば true
bool deliver_one(org::Store& store, std::int64_t now_sec, const std::optional<std::string>& discord_guild, const std::function<Sent(const Notice&)>& send);

//元の投稿のスレッド (無ければ作る) へ、採用資料を添えて送る。誰も呼ばない
Sent send_to_discord(const notify::DiscordRest& rest, const std::string& guild_id, const Notice& notice, const std::vector<Material>& materials);
Sent send_to_slack(const slack::SlackWebApi& api, const Notice& notice);

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
//採用した記事を 1 件だけ登録する。base はこの機械の Memoria。失敗は投げる (60 秒後にもう一度)
void publish_one(org::Store& store, std::int64_t now_sec, const std::string& base, const Fetch& fetch);

} // namespace concordia::knowledge
