// Domain: http-interface
// /v1/inbox — 受信箱を空で返す口 (計画の決定 48、C11、P8)。受信箱は写さない (出所の大半がセッション由来で、確認待ちは管制カードに
// 一本化した) ので、Web の Inbox 画面が壊れないよう TS 版と同じ形の空の一覧を返す:
//   GET  /v1/inbox?client_id=…   {count: 0, active_count: 0, items: []} (cache-control: no-store)。client_id の形が違えば TS 版と同じ 400
//   POST /v1/inbox/:key/read|snooze   TS 版で項目の既読の状態を持たないときと同じ 503 {"error": "inbox item state is not available"}
// Thread-safety: thread-safe (状態を持たない)
#pragma once
#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

std::optional<lapilli::http::ServerResponse> handle_inbox(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
