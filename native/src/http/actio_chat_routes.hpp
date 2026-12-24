// Domain: http-interface
// Actio のチャット連携の口 (TS 版 src/api/actio-chat.ts。計画の決定 61、P9)。
//   POST /v1/actio-chat/request  決めた操作だけを、チームの会社の Bot で Discord・Slack へ中継する (Authorization: Bearer <共有秘密>)
//   POST /v1/actio-chat/review   LLM でバックログを読む口。Cc は LLM のセッションを起こさないので 503 と理由 (決定 1)
#pragma once
#include "actio/chat_proxy.hpp"

#include <lapilli/http/server.hpp>

#include <atomic>
#include <memory>
#include <optional>
#include <string>

namespace concordia::http {

//Thread-safety: thread-safe (running は写しの間で共有する atomic。ほかのメンバは置いた後に変えない)。再入: 呼び返しは無い
struct ActioChatRouteDeps {
	std::string secret;	//空なら 503
	actio::ChatProxy* proxy = nullptr;
	std::shared_ptr<std::atomic<int>> running = std::make_shared<std::atomic<int>>(0);	//同時に 4 つまで
};

bool is_actio_chat(const lapilli::http::ServerRequest& request);
std::optional<lapilli::http::ServerResponse> handle_actio_chat(const ActioChatRouteDeps& deps, const lapilli::http::ServerRequest& request);

} // namespace concordia::http
