// Domain: knowledge-search
// ナレッジ検索の Slack の入出力 (TS 版 src/knowledge-search/slack-adapter.ts。計画の決定 71、P9-13)
//   - メンション (`@Bot ナレッジ検索 <語>`) は元の投稿のスレッドへ返す
//   - ワークフローのステップ knowledge_search は、チャンネルに起点を投稿して以降をそのスレッドへ返し、最後の本文を出力にする
//   - ボタンの結果は、押した人だけに見せる
// Thread-safety: 関数だけ (Slack を待つので、作業の列で呼ぶ)
#pragma once
#include "knowledge_search/service.hpp"
#include "slack/web_api.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::knowledge_search {

inline constexpr const char* kFunctionId = "knowledge_search";

struct SlackDeps {
	Service* service = nullptr;
	const slack::SlackWebApi* api = nullptr;
	std::function<bool(const std::string& user_id)> launch_allowed;
	std::function<void(const std::string&)> log;
};

//まとめの本文と「セッションを起動して試す」のボタン
Json trial_blocks(const std::string& text, std::int64_t request_id);
//メンションの検索なら入力。それ以外は nullopt
std::optional<SearchInput> mention_search(const std::string& team, const Json& event, const std::optional<std::string>& bot_user_id);
void answer_mention(const SlackDeps& deps, const SearchInput& input);
//event は function_executed
void answer_function(const SlackDeps& deps, const Json& event);
//前の起動の控え (ReplyPort::where) から、同じ所への返信先を作る
Service::Reopened reopen(const SlackDeps& deps, const Json& where);
//event は block_actions の payload。このボタンでなければ false
bool is_trial_action(const Json& payload);
void answer_trial(const SlackDeps& deps, const Json& payload);

} // namespace concordia::knowledge_search
