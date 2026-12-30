// Domain: http-interface
#include "http/daily_goal_routes.hpp"

#include "http/admin_guard.hpp"

#include <lapilli/url.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

bool is_date(const std::string& text) {
	if (text.size() != 10) return false;
	for (std::size_t i = 0; i < text.size(); ++i) {
		if (i == 4 || i == 7 ? text[i] != '-' : text[i] < '0' || text[i] > '9') return false;
	}
	return true;
}

//TS 版 workflow/api-gate の本文
Json disabled_body() {
	return Json{{"error", "workflow_disabled"}, {"workflow", "daily_goal"},
		{"reason", "ワークフロー \"デイリーゴール (投稿で登録 → 1 時間ごとのワンショット判定 → 不調時だけ通知)\" は設定で無効です。 "
				   "有効化するには admin.workflow.daily_goal.enabled (または env CONCORDIA_WORKFLOW_DAILY_GOAL_ENABLED) を有効にしてください。"},
		{"setting_key", "admin.workflow.daily_goal.enabled"}, {"env_name", "CONCORDIA_WORKFLOW_DAILY_GOAL_ENABLED"}};
}

ServerResponse answer(daily_goals::Service& service, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto bad_date = [] { return error_response(400, "date must be YYYY-MM-DD"); };
	if (request.method != "GET" || parts.size() > 2 || (parts.size() == 2 && parts[0] != "days")) return error_response(404, "not_found");
	if (parts.empty()) {
		const auto date = lapilli::url::query_get(lapilli::url::parse_query(request.query), "date");
		if (date && !is_date(*date)) return bad_date();
		return json_response(200, Json{{"goals", daily_goals::list_json(service.goals.list(date))}});
	}
	if (parts.size() == 2) return is_date(parts[1]) ? json_response(200, service.day_detail(parts[1])) : bad_date();
	const auto detail = service.detail(parts[0]);
	return detail ? json_response(200, *detail) : error_response(404, "daily goal not found");
}

} // namespace

std::optional<ServerResponse> handle_daily_goals(const DailyGoalRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/daily-goals");
	if (!rest) return std::nullopt;
	auto response = [&] {
		if (context.public_side || !is_local_service(request)) return error_response(403, "local service integration only");
		if (!deps.service) return error_response(503, "daily_goals_unavailable");
		if (!deps.enabled()) return json_response(409, disabled_body());
		return answer(*deps.service, request, path_segments(*rest));
	}();
	response.headers.emplace_back("cache-control", "no-store");
	return response;
}

} // namespace concordia::http
