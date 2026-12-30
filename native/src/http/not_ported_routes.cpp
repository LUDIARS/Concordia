// Domain: http-interface
// @spec Concordia の C++ 化 (新しい役割に合わせて) / 5. Web の画面が呼ぶ口と C++ 版の扱い (P8)
// 写さない口の理由付きの 404 (P8)。説明は not_ported_routes.hpp。
#include "http/not_ported_routes.hpp"

#include <lapilli/json.hpp>

#include <utility>

namespace concordia::http {

namespace {

constexpr std::string_view kNoSessions = "Cc (C++) does not launch or manage LLM sessions; delegation and launch requests go through the federation task ledger";
//登録簿の口は http/org_routes が先に答え、ここに来るのは写していない口だけ
constexpr std::string_view kSubsidiaries = "this part of the subsidiary, team and department features is not ported to Cc (C++) yet (plan P9)";
//辞書の口は http/dictionary_routes が先に答える
constexpr std::string_view kDictionary = "Cc (C++) keeps rules and skills as an organization dictionary; running patrol rules and drafting rules with an LLM are not ported (plan decision 69)";
//一覧と読む口は http/sharing_routes が先に答え、ここに来るのは個人の PC の物を動かす口だけ
constexpr std::string_view kPersonalPc = "Cc (C++) neither reads nor runs anything on a personal PC; each Nexus tidies its own skills and memory and runs its own tools (plan decision 71)";
constexpr std::string_view kDevOnly = "the Vite dev server host list is not used by Cc (C++); it serves web/dist from CONCORDIA_WEB_DIST";
//集計の口は http/cost_routes が先に答える
constexpr std::string_view kCost = "Cc (C++) only sums the usage reported by each Nexus (/v1/cost/overview, /v1/cost/timeseries, /v1/nexus/usage); one-shot call logs are not kept (plan section 9)";
//記録を読む口 (/v1/harness/audit) は http/hook_log_routes が先に答える
constexpr std::string_view kHarness = "each Nexus judges its own hooks; Cc (C++) only shows the reported log (/v1/harness/audit, plan decision 71)";
//作業の一覧 (/v1/work/repos) は http/work_routes が先に答える
constexpr std::string_view kWork = "Cc (C++) does not collect conversations; it only shows the work each Nexus reports (/v1/work/repos, /v1/nexus/work, plan decision 71)";
constexpr std::string_view kDropped = "not part of Cc (C++): reports are dropped, and model choice and per-machine costs live in Nexus (plan decision 71)";

//計画の §5 の表の「理由付き 404」と、これから写す物。/v1/sessions から /v1/stat までは、読む口を http/empty_routes が先に答え、ここに来るのは書き込みだけ
constexpr std::pair<std::string_view, std::string_view> kRoutes[] = {
	{"/v1/admin/web-hosts", kDevOnly},
	{"/v1/admin/spawn-session", kNoSessions},
	{"/v1/admin/stop-session", kNoSessions},
	{"/v1/admin/lictor", kNoSessions},
	{"/v1/admin/ws-cleanup", kNoSessions},
	{"/v1/chores", kNoSessions},
	{"/v1/delegation", kNoSessions},
	{"/v1/subsidiaries", kSubsidiaries},
	{"/v1/teams", kSubsidiaries},
	{"/v1/departments", kSubsidiaries},
	{"/v1/requester-profiles", kSubsidiaries},
	{"/v1/cost", kCost},
	{"/v1/cost-feed", kDropped},
	{"/v1/admin/cost-budget", kDropped},
	{"/v1/model-catalog", kDropped},
	{"/v1/rules", kDictionary},
	{"/v1/harness-rules", kDictionary},
	{"/v1/harness", kHarness},
	{"/v1/skills", kDictionary},
	{"/v1/library", kPersonalPc},
	{"/v1/reports", kDropped},
	{"/v1/developer-tools", kPersonalPc},
	{"/v1/work", kWork},
	{"/v1/sessions", kNoSessions},
	{"/v1/session-logs", kNoSessions},
	{"/v1/instructions/history", kNoSessions},
	{"/v1/stat", kNoSessions},
};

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
