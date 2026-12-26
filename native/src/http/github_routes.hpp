// Domain: http-interface
// GitHub の Issue から作業を始める流れの口 (TS 版 src/api/github.ts。計画の P9-16)。
//   POST /v1/github/webhook                             GitHub からの知らせ。署名 (X-Hub-Signature-256) だけで認める。1 MiB まで
//   GET  /v1/github/issue-runs[?status=a,b&limit=n]     run の一覧 (旗によらず読める)
//   POST /v1/github/issue-runs/:id/{approve|reject|retry}  承認・却下 (理由が要る)・やり直し。管理トークンが要る
// 書く口と webhook は、旗が切なら 503、設定の workflow「github」が切なら 409 (TS 版と同じ文)。webhook は署名を確かめてから答える。
// webhook の pull_request (チームへの知らせ・作業のマージ・GLab の下書き) は写さない。
// Thread-safety: thread-safe
#pragma once
#include "config/env.hpp"
#include "github_issues/service.hpp"
#include "http/access.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct GithubRouteDeps {
	github_issues::Service* service = nullptr;	//DB が無ければ無い
	bool enabled = false;	//CONCORDIA_GITHUB_ISSUE_RUNS
	std::function<bool()> workflow_enabled;	//admin.workflow.github.enabled (既定は切)
	settings::ConfigTables* tables = nullptr;	//webhook の secret の置き場
	const config::Env* env = nullptr;
	std::function<void(const std::string&)> log;
};

//GitHub の答えを待つ書き込みか (作業の列で答える)
bool github_routes_need_lane(const lapilli::http::ServerRequest& request);
std::optional<lapilli::http::ServerResponse> handle_github(const GithubRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
