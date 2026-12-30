// Domain: http-interface
// 定時ジョブの一覧と宛先の設定 (TS 版 src/api/cron-job-agent-routes.ts と register-core.ts の cron-jobs。計画の決定 71)。
//   GET /v1/admin/cron-jobs・PUT /v1/admin/cron-jobs/:name/agent・GET|PUT /v1/admin/cron-jobs-agent-fallback
// 守りは http/admin_guard。TS 版の PUT /v1/admin/cron-jobs/:name (委託のテンプレートの付け替え) は、委託が無いので 404 のまま。
// cron-jobs-agent-fallback の分数は、代役に回すまでの時間ではなく、送り直しを使い切るまでの時間になる。
#pragma once
#include "http/access.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/http/server.hpp>

namespace concordia::http {

struct CronJobRouteDeps {
	bool enabled = false;	//CONCORDIA_CRON_AGENTS。切のとき書く口は 503
	settings::ConfigTables* tables = nullptr;	//無ければこの口は無い (404 のまま)
};

std::optional<std::string> cron_job_agent(const settings::ConfigReader& reader, std::string_view job);	//宛先。無しは動かさない
std::int64_t cron_limit_minutes(const settings::ConfigReader& reader);

std::optional<lapilli::http::ServerResponse> handle_cron_jobs(const CronJobRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
