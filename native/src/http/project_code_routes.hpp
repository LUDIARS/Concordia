// Domain: http-interface
// /v1/project-codes — project code の登録簿の読み口 (TS 版 src/api/project-codes.ts の GET と src/api/project-code-origin.ts の写し)。
//   GET /v1/project-codes              解決に使う一覧 (監査項目・時刻・origin は出さない)
//   GET /v1/project-codes/admin        管理の画面の一覧 (origin・監査項目・通知の設定・改名の履歴・Revisor の登録。チーム・関係会社は P9 まで空)
//   GET /v1/project-codes/:code/origin 登録元の照会 (Revisor の Praesidium が使う)。code の形が違えば 400、無ければ 404
// TS 版と同じく、読み取りには管理トークンも見る人も求めない (公開側は入口の Cernere SSO を通った人だけが来る)。
// 書く口と登録テストの口は http/project_code_write_routes が先に答える。ここに届いた GET 以外は 405。
#pragma once
#include "http/access.hpp"
#include "org/registry.hpp"
#include "pr/revisor_repositories.hpp"
#include "projects/registry.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct ProjectCodeRouteDeps {
	const projects::ProjectCodesRepository* repo = nullptr;
	pr::RepositorySnapshot* revisor = nullptr;	//無ければ「Revisor の状態は分からない」
	//Revisor の登録と食い違う写し (revisor_workflow) を直す口。書く旗が切なら無く、直さずに見せるだけ
	std::function<void(const std::string& code, const std::optional<std::string>& workflow)> repair_workflow;
	org::Store* org = nullptr;	//組織の登録簿。無ければ (ソロなど) チームと関係会社は空
};

//path が /v1/project-codes か /v1/project-codes/... なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_project_codes(const ProjectCodeRouteDeps& deps,
	const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
