// Domain: discord-chat-relay
// 発言・お知らせのチャンネル振り分け (TS 版 src/discord-chat-relay/routing.ts の写し。
// spec/feature/discord-chat-relay.md §受信・§お知らせチャンネル、DCR-INV-02・04・13)。
// Discord に依存しない。呼び出し側が発言の場所 (チャンネル / スレッドなら親) と、
// セッション中継 (Lictor relay) に割り当て済みかどうかの判定を渡す。
#pragma once
#include "chat_relay/targets.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::chat_relay {

struct Place {
	//発言のあったチャンネル (スレッドならスレッド自身)
	std::string channel_id;
	//スレッドなら親チャンネル
	std::optional<std::string> parent_id;
};

enum class RouteKind {
	none,
	//channel_id は target に登録したチャンネル、thread_id はスレッド内の発言のときだけ
	relay,
	//target のチャンネルだがセッション中継にも割り当て済み。中継しない
	conflict,
};

struct Route {
	RouteKind kind = RouteKind::none;
	Target target;
	std::string channel_id;
	std::optional<std::string> thread_id;
};

using IsSessionChannel = std::function<bool(const std::string& channel_id)>;

//有効な target のチャンネル (とその子スレッド) の発言だけを中継先に振る (dcr-C-2)
Route route_chat_message(const std::vector<Target>& targets, const Place& place, const IsSessionChannel& is_session_channel);
//有効な target の noticeChannelIds (とその子スレッド) の投稿だけを中継先に振る (dcr-C-6)
Route route_notice(const std::vector<Target>& targets, const Place& place, const IsSessionChannel& is_session_channel);

} // namespace concordia::chat_relay
