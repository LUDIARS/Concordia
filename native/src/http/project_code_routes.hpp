// /v1/project-codes — project code の登録簿の読み口 (TS 版 src/api/project-codes.ts の GET と src/api/project-code-origin.ts の写し)。
//   GET /v1/project-codes              解決に使う一覧 (監査項目・時刻・origin は出さない)
//   GET /v1/project-codes/admin        管理の画面の一覧 (origin・監査項目・通知の設定・改名の履歴。チーム・関係会社は P9 まで空、
//                                      Revisor との照合は P7e まで行わない)
//   GET /v1/project-codes/:code/origin 登録元の照会 (Revisor の Praesidium が使う)。code の形が違えば 400、無ければ 404
// TS 版と同じく、読み取りには管理トークンも見る人も求めない (公開側は入口の Cernere SSO を通った人だけが来る)。
// 書き込み (登録・更新・削除・チーム・関係会社・Revisor の workflow・Issue ワークフロー・パブリックイシュー・登録テスト) は
// 写していないので、GET 以外は 405 で断る (P8 で足す)。
#pragma once
#include "http/access.hpp"
#include "projects/registry.hpp"

#include <lapilli/http/server.hpp>

#include <optional>

namespace concordia::http {

struct ProjectCodeRouteDeps {
	const projects::ProjectCodesRepository* repo = nullptr;
};

//path が /v1/project-codes か /v1/project-codes/... なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_project_codes(const ProjectCodeRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
