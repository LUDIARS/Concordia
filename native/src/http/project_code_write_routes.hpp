// Domain: http-interface
// /v1/project-codes の書く口と登録テストの口 (TS 版 src/api/project-codes.ts の POST・PATCH・DELETE・PUT と src/api/project-revisor-tests.ts の写し。
// 計画の決定 54)。
//   POST   /v1/project-codes                              登録 (repo_path は作業の根の中の git だけ。名前と origin は省けば実物から取る)
//   PATCH  /v1/project-codes/:code                        一部の更新 (code を変えれば改名として記録する)
//   DELETE /v1/project-codes/:code
//   PUT    /v1/project-codes/:code/{team|subsidiary}      所属チーム・関係会社の置き換え。組織の登録簿が無ければ (ソロなど) 503
//   PUT    /v1/project-codes/:code/revisor-workflow       Revisor の登録の workflow を変え、写しも直す
//   PUT    /v1/project-codes/:code/{github-issue-workflow|public-issues}
//   GET    /v1/project-codes/:code/revisor-tests          登録テストの一覧
//   POST   /v1/project-codes/:code/revisor-tests、DELETE /v1/project-codes/:code/revisor-tests/:name
// 書くのは管理トークンが一致し、CONCORDIA_PROJECT_CODES_WRITE=1 のときだけ (TS 版は入口の境界だけ。決定 23)。
#pragma once
#include "checkouts/lock.hpp"
#include "deploy/notices.hpp"
#include "http/access.hpp"
#include "org/registry.hpp"
#include "pr/revisor_repositories.hpp"
#include "projects/registry.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

struct ProjectCodeWriteDeps {
	bool enabled = false;
	projects::ProjectCodesRepository* repo = nullptr;
	std::function<std::int64_t()> now_ms;
	std::function<std::vector<std::string>()> workspace_roots;
	std::function<checkouts::RepoContext(const std::string& cwd)> inspect_repo;	//git でなければ throw
	org::Store* org = nullptr;	//組織の登録簿
	std::optional<pr::RepositoryAdmin> revisor;
	pr::RepositorySnapshot* revisor_snapshot = nullptr;	//管理の一覧に使う写し。書いたら捨てる
	//新しい登録を「まだ知らせていない」と控える (送るのは最初の push のとき)。無ければ控えない
	std::function<void(const deploy::ProjectCreatedEvent&)> arm_project_notice;
	std::function<void(const std::string& message)> log;
};

//git・Revisor・Excubitor を待つ口か (I/O の糸から外す)
bool project_codes_need_lane(const lapilli::http::ServerRequest& request);

//書く口と登録テストの口なら答える (path が /v1/project-codes の下の GET 以外の全てと /:code/revisor-tests)。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_project_code_write(const ProjectCodeWriteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

//POST /v1/project-codes の中身 (守りの後)。Discord の /project-code add も使う
lapilli::http::ServerResponse register_project_code(const ProjectCodeWriteDeps& deps, const lapilli::Json& body);

} // namespace concordia::http
