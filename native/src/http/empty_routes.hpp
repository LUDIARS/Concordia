// Domain: http-interface
// Cc の C++ 版が中身を持たない口を、TS 版で中身が 1 つも無いときと同じ形で返す (計画の §5・決定 58)。画面が壊れないためのもの。
//   GET /v1/sessions                 {sessions: [], limit, offset} (limit と offset の丸め方も TS 版と同じ)。走行の写しは /v1/monitor と Nexus 側
//   GET /v1/sessions/:id[/...]       404 not_found (fs/ の下は session not found)
//   GET /v1/session-logs             一覧は空、:id は 404 no_session_logs_dir
//   GET /v1/instructions/history     空の一覧。公開側からは 403 local_only
//   /v1/io/...                       Io の行き先が無いときの 503 io_unconfigured
//   GET /v1/stat                     空の一覧、:id は 404 session not found
// 同じ道への書き込み (/v1/io を除く) は取らず、http/not_ported_routes の理由付きの 404 に任せる。
// Thread-safety: thread-safe (状態を持たない)
#pragma once
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

std::optional<lapilli::http::ServerResponse> handle_empty(const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
