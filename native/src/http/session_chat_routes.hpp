// Domain: http-interface
// 動いているセッションと話す口 (計画の決定 83、spec/feature/nexus-cc-intake.md 9.4)。
//   GET  /v1/chat/sessions                              自分の拠点の、終わっていない走行
//   GET  /v1/chat/sessions/:site/:run?after=<印>        文を読む。読んでいる間だけ Nexus から流れる
//   POST /v1/chat/sessions/:site/:run/messages          {"request_id","text"}
//   POST /v1/chat/sessions/:site/:run/replies           {"request_id","prompt_id","choices"?,"text"?}
//   POST /v1/chat/sessions/:site/:run/control           {"request_id","action"} (interrupt / end)
//   GET  /v1/chat/requests/:request_id                  自分が送った物の結果
// Cc の AI との会話 (spec/feature/cc-assistant-chat.md)。相手は、自分の Nexus が開く会話用のセッション
//   GET  /v1/chat/assistant                             使えるか (使えない理由) と、開いてもらえる自分の拠点
//   POST /v1/chat/assistant/sessions                    {"request_id","site_id"?}。会話を開いてもらう。開けた走行は requests/:request_id の run_id
// 使えるのは、SSO で名乗った、その拠点の持ち主だけ。管理者・管理トークン・手元の loopback・クライアントの鍵では使えない (403 owner_only)。
// ほかの人の走行は、有る無しも明かさない (404)。書く口は application/json と、同じオリジンの画面からの要求だけ。
// 旗 CONCORDIA_SESSION_CHAT が切なら 503 session_chat_disabled、CONCORDIA_ASSISTANT_CHAT が切なら Cc の AI の口だけ 503 assistant_chat_disabled。
// Thread-safety: 状態を持たない (SessionChatRelay と ObservationStore が守る)。
#pragma once
#include "http/access.hpp"
#include "interfaces/assistant_passes.hpp"
#include "nexus/intake.hpp"
#include "nexus/session_chat.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace concordia::http {

struct SessionChatRouteDeps {
	nexus::SessionChatRelay* relay = nullptr;	//無ければ旗が切
	nexus::ObservationStore* observations = nullptr;
	interfaces::AssistantPasses* passes = nullptr;	//Cc の AI との会話が切なら空
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;	//UNIX 時刻 (ms)
	//拠点と走行 → 作業の題 (第 7 章で本人が送った物)。無ければ題は null
	std::function<std::map<std::pair<std::string, std::string>, std::string>()> titles;
};

std::optional<lapilli::http::ServerResponse> handle_session_chat(const SessionChatRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
