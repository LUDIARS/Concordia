// Domain: http-interface
// Web で Cc の AI と話す口 (計画の決定 83、spec/feature/cc-assistant-chat.md)。
//   GET    /v1/chat/assistant                      使えるか (使えない理由) と、自分の会話の一覧
//   POST   /v1/chat/assistant/threads              新しい会話
//   GET    /v1/chat/assistant/threads/:id          会話の文。busy は AI が答えている途中
//   POST   /v1/chat/assistant/threads/:id/messages {request_id, text}。202 を返し、答えは後で読む。同じ request_id は 1 度だけ (200)
//   DELETE /v1/chat/assistant/threads/:id          消す
// 使えるのは SSO で名乗った人 (持ち主は user_id) と、公開側でない手元の loopback の画面 (持ち主は "local")。他人の会話は 404。
// クライアントの鍵では使えない (操作の一覧に無い)。書く口は application/json と、同じオリジンの画面からだけ。
// 旗 CONCORDIA_ASSISTANT_CHAT が切なら、どれも 503 assistant_chat_disabled。
// Thread-safety: 状態を持たない。
#pragma once
#include "http/access.hpp"
#include "http/local_names.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::chat {
class AssistantService;
}

namespace concordia::http {

struct AssistantChatRouteDeps {
	chat::AssistantService* service = nullptr;	//旗が切なら空
	std::function<void(const std::string&)> log;
	LocalNames names;	//手元の画面を開く名前
};

std::optional<lapilli::http::ServerResponse> handle_assistant_chat(const AssistantChatRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
