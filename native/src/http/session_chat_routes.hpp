// Domain: http-interface
// 動いているセッションと話す口 (計画の決定 83、spec/feature/nexus-cc-intake.md 9.4)。
//   GET  /v1/chat/sessions                              自分の拠点の、終わっていない走行
//   GET  /v1/chat/sessions/:site/:run?after=<印>        文を読む。読んでいる間だけ Nexus から流れる
//   POST /v1/chat/sessions/:site/:run/messages          {"request_id","text"}
//   POST /v1/chat/sessions/:site/:run/replies           {"request_id","prompt_id","choices"?,"text"?}
//   POST /v1/chat/sessions/:site/:run/control           {"request_id","action"} (interrupt / end)
//   GET  /v1/chat/requests/:request_id                  自分が送った物の結果
// 使えるのは、SSO で名乗った、その拠点の持ち主だけ。管理者・管理トークン・手元の loopback・クライアントの鍵では使えない (403 owner_only)。
// ほかの人の走行は、有る無しも明かさない (404)。書く口は application/json と、同じオリジンの画面からの要求だけ。
// 旗 CONCORDIA_SESSION_CHAT が切なら 503 session_chat_disabled。
// Thread-safety: 状態を持たない (SessionChatRelay と ObservationStore が守る)。
#pragma once
#include "http/access.hpp"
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
	std::map<std::string, std::string> owners;	//拠点 ID → Cernere の利用者 ID
	std::function<std::int64_t()> now_ms;	//UNIX 時刻 (ms)
	//拠点と走行 → 作業の題 (第 7 章で本人が送った物)。無ければ題は null
	std::function<std::map<std::pair<std::string, std::string>, std::string>()> titles;
};

std::optional<lapilli::http::ServerResponse> handle_session_chat(const SessionChatRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
