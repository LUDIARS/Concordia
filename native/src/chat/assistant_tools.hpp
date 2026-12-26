// Domain: chat-platforms
// Cc の AI に渡す道具 (計画の決定 83)。操作の一覧の read と write を、cc_read と cc_write の 2 つの道具にまとめる。
//   - 操作 (50 余り) を 1 つずつ道具にすると定義が 1 万字を超え、要求のたびに費用になる。名前と欄を 1 行ずつ説明に並べて半分以下にし、入力は動かす前に一覧の型で確かめる。
//     間違えたときだけ、その操作の JSON Schema を誤りの答えに入れて返す。
//   - 送り直しの ID と出し手の名前は AI に書かせず、ここで入れる (同じ発言の同じ中身は 1 度だけになる)。
//   - 人の権限が要る操作は載せない。載っていない物を頼まれたら、動かさずに断る。口の側 (http の pass_assistant) でも断る。
// Thread-safety: 純関数だけ (dispatch が thread-safe なら複数の糸から呼べる)。
#pragma once
#include "ai/messages.hpp"
#include "chat/assistant_store.hpp"
#include "interfaces/catalog.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::chat {

//AI に渡す操作か (read と write のうち、AI でも動き、人の承認を飛ばさない物)
bool offered(const interfaces::Operation& operation);

const std::vector<ai::Tool>& assistant_tools();

using Dispatch = std::function<lapilli::http::ServerResponse(const interfaces::Call&)>;

struct ToolOutcome {
	ai::ToolResult result;
	std::optional<UsedOperation> used;	//一覧にある操作を頼まれたとき
};
//turn_key は発言ごとの ID (送り直しの ID の元)
ToolOutcome run_assistant_tool(const ai::ToolCall& call, const std::string& turn_key, const Dispatch& dispatch);

} // namespace concordia::chat
