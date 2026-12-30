// Domain: chat-platforms
// 審査の掲示のボタンの受け口 (計画の決定 46、P7j)。Gateway の INTERACTION_CREATE のうち部品 (type 3) で、customId が
// "test:<action>:<id>" のものだけを受ける (TS 版 commands.ts の parseTestControlId の分岐と test-forum-actions.ts の写し)。
//   - 決めたギルドの外からは断る (slash コマンドと同じ)
//   - マージ (test:merge) はボタンだけ。merge_test に渡す
//   - テスト開始・実行設定の選択 (test:start / provider / effort) は C++ 版では受けない (決定 1・13)。本人にだけ理由を返す
// 答えは REST の interaction の callback (type 4 = 本人にだけ見せる文、type 7 = 押された投稿の書き換え)・followup の webhook・
// @original の編集で返す。interaction の token は URL にしか載せず、ログや例外の文言には出さない。
#pragma once
#include "notify/discord_rest.hpp"
#include "notify/test_forum_merge.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::notify {

struct ComponentInteraction {
	std::string id;
	std::string token;
	std::string application_id;
	std::optional<std::string> guild_id;
	std::string channel_id;
	std::string user_id;
	std::string custom_id;
	int component_type = 0;	//2 = ボタン、3 = 文字列の選択
	std::string message_id;
};
//INTERACTION_CREATE の d が部品 (type 3) なら読む。形が違えば nullopt
std::optional<ComponentInteraction> parse_component_interaction(const lapilli::Json& data);

//INTERACTION_CREATE の窓の送信 (type 5)
struct ModalSubmit {
	ComponentInteraction base;	//custom_id は窓の物。component_type と message_id は使わない
	std::map<std::string, std::string> fields;
};
std::optional<ModalSubmit> parse_modal_submit(const lapilli::Json& data);

//答え方の口 (REST か、試験の偽物)。失敗は投げる
struct ComponentResponder {
	std::function<void(const ComponentInteraction&, const lapilli::Json& callback)> callback;	//POST /interactions/{id}/{token}/callback
	std::function<void(const ComponentInteraction&, const lapilli::Json& message)> follow_up;	//POST /webhooks/{app}/{token}
	std::function<void(const ComponentInteraction&, const lapilli::Json& message)> edit_original;	//PATCH .../messages/@original
};
ComponentResponder rest_component_responder(const DiscordRest& rest);

inline constexpr std::string_view kTestControlLegacyReply = "この操作面は古い形式です。投稿を更新してからやり直してください。";

struct TestForumButtonDeps {
	std::string guild_id;
	TestForumMergeDeps merge;
	ComponentResponder responder;
};

//審査の掲示のボタンなら答えて true。違えば何もせず false (呼ぶ側が他の部品へ回す)
bool handle_test_forum_component(const ComponentInteraction& interaction, const TestForumButtonDeps& deps);

} // namespace concordia::notify
