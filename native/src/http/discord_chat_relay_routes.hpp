// Domain: http-interface
// /v1/admin/discord-chat-relay — Discord チャット中継の中継トークンの管理の口 (TS 版 src/discord-chat-relay/admin-route.ts の写し。
// spec/feature/discord-chat-relay.md §中継トークン、DCR-INV-11)。
//   GET    /targets                              登録済み target ごとの {name, enabled, channel_ids, relay_token_set}
//   PUT    /targets/:target/secrets/:field       中継トークンを入力・差し替え ({"value":"..."}、field は relay_token だけ)
//   DELETE /targets/:target/secrets/:field       消す
// 値は書き込むだけで読み返さない。未登録の target (enabled は問わない)・未知の field は 404、空 / 4096 文字超の値は 400 で保存しない。
// TS 版は入口の境界だけで守るが、C++ 版は LINE の管理の口と同じく、読むのは管理者か公開側でない loopback、
// 書くのは管理トークン (x-concordia-admin-token) が一致したときだけにする (TS 版より厳しい)。
#pragma once
#include "chat_relay/targets.hpp"
#include "http/access.hpp"
#include "line_webhook/secrets.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace concordia::http {

struct DiscordChatRelayAdminDeps {
	//無ければ 503 discord_chat_relay_unavailable (CONCORDIA_DISCORD_CHAT_RELAY を立てていない)
	line_webhook::SettingsStore* settings = nullptr;
	std::function<std::vector<chat_relay::Target>()> targets;
};

//path が /v1/admin/discord-chat-relay か その下なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_discord_chat_relay_admin(const DiscordChatRelayAdminDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
