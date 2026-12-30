// Domain: org-key-budget
// Anthropic Messages API (`POST /v1/messages`) の要求と応答の形 (計画の決定 71。TS 版 src/consultation/api/anthropic-consult-client.ts と
// src/org-budget/one-shot-usage.ts に当たる)。
//   - thinking は送らない (今のモデルは既定で adaptive)。深さは output_config.effort で決める。
//   - 決まった形の答えは output_config.format (json_schema) で受ける。文の中の JSON を探さない。
//   - サーバー側の道具は Web 検索と Web 取得だけ。モデルが直接呼ぶ形だけを許す (allowed_callers: direct)。
//   - Cc の側で動かす道具 (tools) は、tool_use で止まったときだけ動かし、結果を 1 つの発言にまとめて返す。どれを使うかはモデルに任せる
//     (tool_choice は送らない)。道具の往復は同じ頭を何度も送るので、5 分のキャッシュ (cache_control) を付ける。
//   - 安全上の拒否に備えてサーバー側の切り替え (fallbacks: default) を付ける。Haiku には無いので付けない。
//   - pause_turn は応答をそのまま assistant として足して送り直す。切り替えが起きた応答は、切り替えの前の thinking などを落としてから送る。
// Thread-safety: 純関数だけ。
#pragma once
#include "ai/price.hpp"
#include "thinking/desk.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ai {

using lapilli::json::Json;

using thinking::FetchedPage;
using thinking::Image;

//Cc の側で動かす道具
struct Tool {
	std::string name;
	std::string description;
	Json input_schema;
};
struct ToolCall {
	std::string id;
	std::string name;
	Json input;	//モデルが書いた物。形は動かす側が確かめる
};
struct ToolResult {
	std::string text;
	bool is_error = false;
};

//前の発言。文だけを持つ (前の回の thinking と道具の往復は持ち越さない)
struct Turn {
	bool assistant = false;
	std::string text;
};

//考える仕事に、管制の中でだけ使う物 (会話の続き・道具・取り消し) を足した要求
struct Request : thinking::Work {
	std::string system;
	std::vector<Turn> history;	//prompt より前の発言。古い順で、利用者の発言から始める
	std::vector<std::string> allowed_domains;	//Web 検索と Web 取得で見てよい所。空なら限らない
	std::vector<Tool> tools;
	std::function<ToolResult(const ToolCall&)> run_tool;	//tools があるときは要る。名前の合った道具と、object の入力だけが来る
	int max_tool_calls = 8;	//ひと続きで動かす数。超えた分は動かさずに断り、その次の答えで終わらせる
	std::function<bool()> cancelled;	//true になったら、次の要求も道具も始めない
};

//messages は [{role, content}]
Json request_body(const Request& request, const std::string& model, const Json& messages);
Json first_messages(const Request& request);
CallEstimate estimate_of(const Request& request, const Json& body, bool first);
//サーバー側の切り替えの beta を使うか
bool uses_fallback(const std::string& model);

struct Response {
	std::string stop_reason;
	std::string model;
	std::string text;	//最後の text ブロック。道具の前置きは入らない
	std::vector<FetchedPage> pages;
	std::optional<Usage> usage;	//壊れている、または切り替えが起きて 1 つの単価で数えられないときは nullopt
	Json content = Json::array();
};
Response parse_response(const Json& body);
//応答の中の道具の呼び出し (tool_use)。読めない呼び出しが 1 つでもあれば空
std::vector<ToolCall> tool_calls_of(const Json& content);
//応答の content を次の要求の assistant として送れる形にする
Json echoable_content(const Json& content);

} // namespace concordia::ai
