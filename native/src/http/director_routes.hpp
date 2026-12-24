// Domain: http-interface
// Director の案件・工程の口 (TS 版 src/api/director.ts の写し。計画の決定 71)。
//   GET  /v1/director/cases[?team_id&limit]・/v1/director/cases/:id・/v1/director/issue-signals?team_id[&days]
//   POST /v1/director/cases・/cases/:id/steps・/cases/:id/steps/:step/decisions・/cases/:id/plan・/cases/:id/plan/action
//   PATCH /v1/director/cases/:id/steps/:step
// 守りは http/admin_guard (読む=管理者か公開側でない loopback、書く=管理トークン)。書く側は CONCORDIA_DIRECTOR=1 のときだけ (切なら 503 director_disabled)。
#pragma once
#include "director/service.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

namespace concordia::http {

struct DirectorRouteDeps {
	bool write_enabled = false;
	director::Service* service = nullptr;	//無ければ 503 director_unavailable
	std::function<void(const std::string&)> log;
};

std::optional<lapilli::http::ServerResponse> handle_director(const DirectorRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
