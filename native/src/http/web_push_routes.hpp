// Domain: http-interface
// /v1/push — Web Push の購読の口 (TS 版 src/api/push.ts の写し、spec/feature/session-message-webui-chat.md §1.4)。
//   GET    /v1/push/vapid-public-key   {"public_key": <VAPID の公開鍵の base64url>}
//   POST   /v1/push/subscriptions      {client_id, subscription: {endpoint, keys: {p256dh, auth}}} → {"ok":true}
//   DELETE /v1/push/subscriptions      {client_id, endpoint} → {"ok":true} (その client の購読だけを消す)
// 購読と解除は TS 版と同じく、Content-Type が application/json でなければ 415 (ブラウザの他所からの要求に事前確認を強いる)、
// Sec-Fetch-Site があって same-origin でなければ 403。入力の誤りは 400 で、本文の error は ZodError の message。
// 誰が購読できるかは TS 版と同じ (入口 = 公開側なら Cernere の SSO を通った人)。購読したときの人 (Cernere の利用者) を覚え、
// 持ち主の付いた管制カードはその人の購読にだけ送る (計画の決定 55)。人の分からない購読 (loopback) に届くのは共有のカードだけ。
// 応答に購読値と秘密鍵は出さない (出してよいのは公開鍵だけ)。CONCORDIA_WEB_PUSH を立てていなければ 503。
#pragma once
#include "http/access.hpp"
#include "web_push/repository.hpp"
#include "web_push/subscription_check.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct WebPushRouteDeps {
	//無ければ 503 web_push_unavailable
	web_push::WebPushRepository* repo = nullptr;
	web_push::EndpointPolicy policy;
	std::string public_key;
	//秒 (UNIX 時刻)
	std::function<std::int64_t()> now_seconds;
};

//path が /v1/push か その下なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_web_push(const WebPushRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
