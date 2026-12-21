// 写さない口の理由付きの 404 (P8)。説明は not_ported_routes.hpp。
#include "http/not_ported_routes.hpp"

#include <lapilli/json.hpp>

#include <array>
#include <utility>

namespace concordia::http {

namespace {

constexpr std::string_view kNoSessions = "Cc (C++) does not launch or manage LLM sessions; delegation and launch requests go through the federation task ledger";
constexpr std::string_view kSubsidiaries = "subsidiaries, teams and departments are not ported to Cc (C++) yet (plan P9)";
constexpr std::string_view kDevOnly = "the Vite dev server host list is not used by Cc (C++); it serves web/dist from CONCORDIA_WEB_DIST";
constexpr std::string_view kUndecided = "not ported to Cc (C++); whether to port it is waiting for a decision (plan section 5)";

//計画の §5 の表の「理由付き 404」と「判断待ち」
constexpr std::array<std::pair<std::string_view, std::string_view>, 54> kRoutes = {{
	{"/v1/admin/web-hosts", kDevOnly},
	{"/v1/admin/spawn-session", kNoSessions},
	{"/v1/admin/stop-session", kNoSessions},
	{"/v1/admin/lictor", kNoSessions},
	{"/v1/admin/ws-cleanup", kNoSessions},
	{"/v1/chores", kNoSessions},
	{"/v1/delegation", kNoSessions},
	{"/v1/launch-proposals", kNoSessions},
	{"/v1/subsidiaries", kSubsidiaries},
	{"/v1/service-status/subsidiaries", kSubsidiaries},
	{"/v1/teams", kSubsidiaries},
	{"/v1/departments", kSubsidiaries},
	{"/v1/requester-profiles", kSubsidiaries},
	{"/v1/cost", kUndecided},
	{"/v1/cost-feed", kUndecided},
	{"/v1/admin/cost-budget", kUndecided},
	{"/v1/admin/budgets", kUndecided},
	{"/v1/model-catalog", kUndecided},
	{"/v1/rules", kUndecided},
	{"/v1/harness-rules", kUndecided},
	{"/v1/harness", kUndecided},
	{"/v1/skills", kUndecided},
	{"/v1/library", kUndecided},
	{"/v1/use-cases", kUndecided},
	{"/v1/reports", kUndecided},
	{"/v1/director", kUndecided},
	{"/v1/developer-tools", kUndecided},
	{"/v1/machines", kUndecided},
	{"/v1/setup", kUndecided},
	{"/v1/work", kUndecided},
	{"/v1/github/issue-runs", kUndecided},
	{"/v1/discord/relay-health", kUndecided},
	{"/v1/owner-device-keys", kUndecided},
	{"/v1/bounty", kUndecided},
	{"/v1/admin/auto-loop", kUndecided},
	{"/v1/admin/bounty", kUndecided},
	{"/v1/admin/inject-manuals", kUndecided},
	{"/v1/admin/inject-sources", kUndecided},
	{"/v1/admin/knowledge-channels", kUndecided},
	{"/v1/admin/management", kUndecided},
	{"/v1/admin/reaction-action-policies", kUndecided},
	{"/v1/admin/reaction-mappings", kUndecided},
	{"/v1/admin/reaction-skill-workflows", kUndecided},
	{"/v1/admin/reaction-workflow", kUndecided},
	{"/v1/reaction-workflow", kUndecided},
	{"/v1/admin/cron-jobs-agent-fallback", kUndecided},
	{"/v1/sessions", kNoSessions},
	{"/v1/session-logs", kNoSessions},
	{"/v1/instructions/history", kNoSessions},
	{"/v1/io", kNoSessions},
	{"/v1/stat", kNoSessions},
	{"/v1/monitor", "the monitor is not ported yet; it will be built from Nexus observations (plan decision 49)"},
	{"/v1/control/sessions", "the session list is not ported yet; it will be built from Nexus observations (plan decision 49)"},
	{"/v1/admin/settings", "the settings registry is not ported yet (plan P8)"},
}};

} // namespace

std::optional<std::string_view> not_ported_reason(std::string_view path) {
	for (const auto& [prefix, reason] : kRoutes) {
		if (path == prefix) return reason;
		if (path.size() > prefix.size() && path.substr(0, prefix.size()) == prefix && path[prefix.size()] == '/') return reason;
	}
	return std::nullopt;
}

std::optional<lapilli::http::ServerResponse> handle_not_ported(const lapilli::http::ServerRequest& request) {
	const auto reason = not_ported_reason(request.path);
	if (!reason) return std::nullopt;
	return lapilli::http::ServerResponse::json(404,
		lapilli::json::stringify(lapilli::json::Json{{"error", "not_ported"}, {"detail", std::string(*reason)}}));
}

} // namespace concordia::http
