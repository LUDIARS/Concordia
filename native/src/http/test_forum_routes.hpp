// Domain: http-interface
// 審査の掲示 (Test Forum) の運用の口 (P7i)。TS 版 src/api/test-forum-admin.ts の写し:
//   POST /v1/discord/test-forum/purge-closed  {"subsidiary_id": string(1..100) | null}  (strict。ほかの鍵があれば 400)
//     閉じた投稿のスレッドを一括で消す。受付だけを返し (202 {"accepted":true,"subsidiary_id":...})、消すのは掲示の糸が後で行う。
//     本文が読めない・形が違えば 400 {"error":"invalid_body"} (TS 版と同じ)。
// TS 版との違い:
//   - TS 版は loopback の /v1 に置くだけ。C++ 版は管理者 (公開ホストで通った owner / admin、管理トークン) か、公開側でない loopback の
//     内側だけを通す (それ以外は 403 loopback_only。/v1/federation/tasks と同じ)
//   - 掲示が切 (CONCORDIA_DISCORD_TEST_FORUM が 1 でない、Forum が決まっていない) なら 503 test_forum_disabled
//   - POST 以外は 405 method_not_allowed (TS 版は 404)
//   - subsidiary_id が null でない (子会社の掲示) 受付は 202 で受けて何もしない。子会社の Bot は P9 (TS 版も本社の Bot は自社の分しか消さない)
#pragma once
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct TestForumRouteDeps {
	bool enabled = false;
	//受け付けた削除を掲示の糸へ渡す (null は本社)
	std::function<void(const std::optional<std::string>& subsidiary_id)> request_purge;
};

std::optional<lapilli::http::ServerResponse> handle_test_forum_admin(const TestForumRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
