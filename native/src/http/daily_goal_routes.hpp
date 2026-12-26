// Domain: http-interface
// デイリーゴールの口 (TS 版 src/api/daily-goal-run.ts。計画の決定 71、P9)。読むだけ。
//   GET /v1/daily-goals?date=YYYY-MM-DD・/v1/daily-goals/:id・/v1/daily-goals/days/:date
// この機械の中のサービスからだけ受ける (公開側・ブラウザ・中継を通った要求は 403)。設定の workflow.daily_goal が切なら 409。
// 登録・停止・まとめの再送は人の判断なので口を持たず、Discord の本人の操作だけで行う。
#pragma once
#include "daily_goals/service.hpp"
#include "http/access.hpp"

#include <lapilli/http/server.hpp>

namespace concordia::http {

struct DailyGoalRouteDeps {
	daily_goals::Service* service = nullptr;	//無ければ 503 daily_goals_unavailable
	std::function<bool()> enabled;
};

std::optional<lapilli::http::ServerResponse> handle_daily_goals(const DailyGoalRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
