// Domain: http-interface
// 操作の一覧のうち、Cc の画面だけが使う物 (組織・プロジェクト)。処理と許可は /v1 の口が持つ。
// 予算 (/v1/admin/budgets) は、読む物も管理者本人だけの口なので、GET でも human にする。
#include "interfaces/catalog_parts.hpp"

#include <string>
#include <tuple>
#include <utility>

namespace concordia::interfaces {

namespace {

Input company() { return query(described(text("subsidiary_id", 1, 120), "会社の ID。省くか、空白だけなら本社")); }
Input reason(std::size_t max = 500) { return body_optional(described(text("reason", 0, max), "記録に残る理由")); }
//小数も受ける数
Field number(const char* name, double min, double max) { return {name, http::zod::number().min(min).max(max), Json{{"type", "number"}, {"minimum", min}, {"maximum", max}}}; }
Input page_offset() { return query(integer("offset", 0, 1'000'000'000)); }

void add_departments(std::vector<Operation>& out) {
	out.push_back(screen(read("departments", "list", "/v1/departments", "会社ごとの部署の一覧", {company(), query(choice("include_archived", {"1"})), query(choice("all_organizations", {"1"}))})));
	out.push_back(screen(read("departments", "get", "/v1/departments/:id", "部署 1 件の設定", {in_path("id")})));
	out.push_back(screen(human("departments", "create", "POST", "/v1/departments", "部署を作る。会社は後から変えられない",
		{body(text("name", 1, 100)), body(described(text("slug", 1, 100), "小文字の英数字と - だけの短い名前")), body_optional(text("subsidiary_id", 1, 120))})));
	out.push_back(screen(human("departments", "update", "PATCH", "/v1/departments/:id", "部署の名前・設定・ルールを変える。settings は全部を入れ替える",
		{in_path("id"), body_optional(text("name", 1, 100)), body_optional(text("slug", 1, 100)), body_optional(text("description", 0, 2000)), body_optional(json_value("settings")),
			body_optional(text("rules_text", 0, 50'000)), body_optional(integer("sort_order", -1'000'000, 1'000'000)), body_optional(nullable(text("use_case_id", 1, 120))),
			body_optional(flag("is_default"))})));
	out.push_back(screen(human("departments", "archive", "POST", "/v1/departments/:id/archive", "部署を廃止する", {in_path("id")})));
	out.push_back(screen(human("departments", "restore", "POST", "/v1/departments/:id/restore", "廃止した部署を戻す", {in_path("id")})));
}

void add_teams(std::vector<Operation>& out) {
	out.push_back(screen(human("teams", "create", "POST", "/v1/teams", "チームを作る",
		{body(text("name", 1, 100)), body(described(text("slug", 1, 100), "小文字の英数字と - だけの短い名前")), body_optional(text("subsidiary_id", 1, 120)), body_optional(texts("repos", 0, 200, 500))})));
	out.push_back(screen(human("teams", "update", "PATCH", "/v1/teams/:id", "チームの名前・リポジトリ・決まりを変える。settings は全部を入れ替える",
		{in_path("id"), body_optional(text("name", 1, 100)), body_optional(texts("repos", 0, 200, 500)), body_optional(json_value("settings")), body_optional(text("rules_text", 0, 50'000))})));
}

void add_people(std::vector<Operation>& out) {
	const auto platform = [] { return choice("platform", {"discord", "slack"}); };
	const auto role = [] { return choice("role", {"staff", "manager", "executive"}); };
	out.push_back(screen(human("staff", "add", "POST", "/v1/staff", "社員名簿へ人を足す",
		{body(platform()), body(text("platform_user_id", 1, 64)), body_optional(text("display_name", 0, 200)), body(role()), body_optional(text("note", 0, 2000))})));
	out.push_back(screen(human("staff", "update", "PATCH", "/v1/staff/:platform/:platform_user_id", "社員の役職かメモを変える",
		{in_path("platform", 20), in_path("platform_user_id", 64), body_optional(role()), body_optional(text("note", 0, 2000))})));
	out.push_back(screen(human("staff", "remove", "DELETE", "/v1/staff/:platform/:platform_user_id", "社員名簿から外す", {in_path("platform", 20), in_path("platform_user_id", 64)})));
	out.push_back(screen(read("requesters", "list", "/v1/requester-profiles", "会社ごとの依頼者メモの一覧", {company()})));
	out.push_back(screen(human("requesters", "save", "PUT", "/v1/requester-profiles", "依頼者メモを足す・書き直す",
		{body_optional(nullable(text("subsidiary_id", 1, 120))), body(platform()), body(text("platform_user_id", 1, 64)), body_optional(text("display_name", 0, 100)), body_optional(text("skill_level", 0, 200)),
			body_optional(text("role_title", 0, 200)), body_optional(text("activities", 0, 4000)), body_optional(text("notes", 0, 8000))})));
	out.push_back(screen(human("requesters", "remove", "DELETE", "/v1/requester-profiles/:id", "依頼者メモを消す", {in_path("id")})));
}

void add_subsidiaries(std::vector<Operation>& out) {
	const auto fields = [] {
		return std::vector<Input>{body_optional(text("display_name", 0, 120)), body_optional(text("description", 0, 2000)), body_optional(choice("platform", {"discord", "slack"})),
			body_optional(choice("mode", {"subsidiary", "desk"})), body_optional(flag("enabled")), body_optional(nullable(text("guild_id", 0, 64))), body_optional(nullable(text("channel_id", 0, 64))),
			body_optional(text("guard_model", 0, 64)), body_optional(text("guard_scope", 0, 8000)), body_optional(nullable(text("default_team_id", 1, 120))), body_optional(texts("projects", 0, 200, 120))};
	};
	const auto with = [&](std::vector<Input> first) {
		for (auto& field : fields()) first.push_back(std::move(field));
		return first;
	};
	out.push_back(screen(read("subsidiaries", "list", "/v1/subsidiaries", "子会社と本社内の窓口の一覧。トークンは、あるかどうかだけ")));
	out.push_back(screen(read("subsidiaries", "get", "/v1/subsidiaries/:id", "子会社 1 件と、委託の写し・ロック・最近の依頼・チーム", {in_path("id")})));
	out.push_back(screen(human("subsidiaries", "create", "POST", "/v1/subsidiaries", "子会社か、本社内の窓口を足す", with({body(text("name", 1, 120))}))));
	out.push_back(screen(human("subsidiaries", "update", "PATCH", "/v1/subsidiaries/:id", "子会社の設定を変える", with({in_path("id")}))));
	out.push_back(screen(human("subsidiaries", "remove", "DELETE", "/v1/subsidiaries/:id", "子会社を消す。チームを持つ物は消せない", {in_path("id")})));
	out.push_back(screen(human("subsidiaries", "unlock", "DELETE", "/v1/subsidiaries/:id/locks/:platform/:platform_user_id", "受付を止められた人を解く",
		{in_path("id"), in_path("platform", 20), in_path("platform_user_id", 64)})));
	out.push_back(screen(human("subsidiaries", "set-notice-projects", "PUT", "/v1/subsidiaries/:id/deploy-notify-projects", "配備の知らせを送るプロジェクトを決める", {in_path("id"), body(texts("projects", 0, 200, 120))})));
	out.push_back(screen(read("subsidiaries", "open-services", "/v1/service-status/subsidiaries/:id/settings", "子会社に見せている拠点とサービス", {in_path("id")})));
	out.push_back(screen(read("subsidiaries", "service-choices", "/v1/service-status/subsidiaries/:id/candidates", "見せられる拠点と、今選んでいる拠点のサービス", {in_path("id")})));
	out.push_back(screen(human("subsidiaries", "set-open-services", "PUT", "/v1/service-status/subsidiaries/:id/settings", "子会社に見せる拠点とサービスを決める",
		{in_path("id"), body(texts("sites", 0, 200, 120)), body(texts("services", 0, 1000, 1500))})));
}

void add_budget(std::vector<Operation>& out) {
	out.push_back(screen(human("budget", "switch", "GET", "/v1/admin/budgets/stop", "Cc の AI を止めているか")));
	out.push_back(screen(human("budget", "set-org", "PUT", "/v1/admin/budgets/org/:vendor", "組織の上限を変える。day と month は {usd, turns}",
		{in_path("vendor", 20), body(json_value("day")), body(json_value("month")), body(described(number("reserve_usd", 0, 1'000'000), "取り置き (USD)")), reason()})));
	out.push_back(screen(human("budget", "set-self", "PUT", "/v1/admin/budgets/self", "Cc 自身の上限を変える。day と month は {usd, turns}", {body(json_value("day")), body(json_value("month")), reason()})));
	out.push_back(screen(human("budget", "ledger", "GET", "/v1/admin/budgets/ledger", "AI の呼び出しごとの使用の記録", {limit(200), page_offset()})));
	out.push_back(screen(human("budget", "refusals", "GET", "/v1/admin/budgets/refusals", "上限などで断った呼び出しの記録", {limit(200), page_offset()})));
	out.push_back(screen(human("budget", "log", "GET", "/v1/admin/budgets/log", "予算の画面で行った操作の記録", {limit(200), page_offset()})));
}

void add_bounty(std::vector<Operation>& out) {
	out.push_back(screen(read("bounty", "reports", "/v1/bounty/reports", "バグ報告の一覧。原文は入らない",
		{query(choice("status", {"received", "needs_info", "rejected", "duplicate", "accepted", "fix_pending", "fixing", "fix_submitted", "deployed", "withdrawn"})), query(text("project", 1, 64)),
			query(described(text("company", 1, 120), "会社の ID。hq は本社")), query(described(text("event", 1, 100), "企画の ID。none は企画外")), limit(100), page_offset()})));
	out.push_back(screen(read("bounty", "report", "/v1/bounty/reports/:id", "バグ報告 1 件の原文・判定・履歴", {in_path("id")})));
	out.push_back(screen(read("bounty", "events", "/v1/bounty/events", "バグ報告の企画の一覧")));
	out.push_back(screen(read("bounty", "key", "/v1/admin/bounty/cocoiru-key", "Cocoiru の鍵が設定済みか。値は出ない")));
	out.push_back(screen(human("bounty", "judge", "POST", "/v1/admin/bounty/reports/:id/judgement", "報告の判定・深刻度・自己起因を変える",
		{in_path("id"), body_optional(choice("verdict", {"accepted", "duplicate", "rejected", "needs_info"})), body_optional(nullable(choice("severity", {"s1", "s2", "s3", "s4"}))),
			body_optional(flag("self_inflicted")), body_optional(text("duplicate_of", 1, 200)), body(text("reason", 1, 1000))})));
	out.push_back(screen(human("bounty", "decide-appeal", "POST", "/v1/admin/bounty/reports/:id/appeal-decision", "再審を認めるか退けるかを決める",
		{in_path("id"), body(flag("uphold")), body_optional(choice("verdict", {"accepted", "duplicate", "rejected"})), body_optional(text("duplicate_of", 1, 200)), body(text("reason", 1, 1000))})));
	out.push_back(screen(human("bounty", "retry-task", "POST", "/v1/admin/bounty/reports/:id/retry-task", "採用した報告のタスクを、もう一度作る", {in_path("id")})));
	out.push_back(screen(human("bounty", "close", "POST", "/v1/admin/bounty/reports/:id/close", "反映を確かめた報告を閉じる", {in_path("id"), body(text("evidence", 1, 1000))})));
	out.push_back(screen(human("bounty", "update-event", "PATCH", "/v1/admin/bounty/events/:id", "企画の題名・案内・対象を変える",
		{in_path("id"), body_optional(text("title", 1, 100)), body_optional(text("guidance", 0, 1000)), body_optional(texts("projects", 1, 50, 64)), body_optional(texts("channels", 1, 3, 20))})));
	out.push_back(screen(human("bounty", "end-event", "POST", "/v1/admin/bounty/events/:id/end", "企画を早く終える", {in_path("id")})));
}

void add_management(std::vector<Operation>& out) {
	const auto flags = [] { return std::vector<Input>{body_optional(flag("allow_ai_only_evidence")), body_optional(flag("autonomous_evaluation"))}; };
	out.push_back(screen(read("missions", "list", "/v1/admin/management/missions", "dots に任せた任務の一覧")));
	std::vector<Input> mission{body(text("name", 1, 100)), body(texts("project_codes", 1, 100, 100)), body(text("goal", 1, 4000)), body(texts("allowed_kinds", 0, 50, 41)), body_optional(texts("human_gate_kinds", 0, 50, 41)),
		body_optional(flag("requires_effect_check"))};
	for (auto& mission_flag : flags()) mission.push_back(std::move(mission_flag));
	out.push_back(screen(human("missions", "create", "POST", "/v1/admin/management/missions", "任務を作る。つなぐ鍵はこの答えにだけ出る", std::move(mission))));
	std::vector<Input> change{in_path("id")};
	for (auto& change_flag : flags()) change.push_back(std::move(change_flag));
	out.push_back(screen(human("missions", "update", "PATCH", "/v1/admin/management/missions/:id", "任務で AI に任せる範囲を変える", std::move(change))));
	out.push_back(screen(human("missions", "stop", "POST", "/v1/admin/management/missions/:id/stop", "任務を止める", {in_path("id")})));
	out.push_back(screen(human("missions", "resume", "POST", "/v1/admin/management/missions/:id/resume", "止めた任務を再開する", {in_path("id")})));
	out.push_back(screen(human("missions", "renew-token", "POST", "/v1/admin/management/missions/:id/token", "任務のつなぐ鍵を作り直す。鍵はこの答えにだけ出る", {in_path("id")})));
	out.push_back(screen(read("missions", "requests", "/v1/admin/management/requests", "dots が出した依頼と、今できること", {query(text("mission_id", 1, 200)), limit(500)})));
	for (const auto& [verb, action, summary] : {std::tuple{"approve", "approve", "dots の依頼を承認する"}, std::tuple{"reject", "reject", "dots の依頼を却下する"}, std::tuple{"accept", "accept", "依頼の成果を受け入れる"},
			 std::tuple{"effect-confirmed", "effect_confirmed", "効果があったと記録する"}, std::tuple{"effect-not-met", "effect_not_met", "効果が無かったと記録する"}}) {
		out.push_back(screen(human("missions", verb, "POST", (std::string("/v1/admin/management/requests/:id/") + action).c_str(), summary, {in_path("id"), body(described(text("actor", 1, 200), "決めた人"))})));
	}
}

void add_projects(std::vector<Operation>& out) {
	const auto toggles = [] {
		return std::vector<Input>{body_optional(flag("domain_review")), body_optional(flag("ddd_enabled")), body_optional(flag("contract_enabled")), body_optional(flag("tests_required")),
			body_optional(flag("ontime_tests_required")), body_optional(flag("conflux_flow"))};
	};
	out.push_back(screen(read("projects", "settings", "/v1/project-codes/admin", "プロジェクトごとの設定・所属・審査の登録と、選べるチームと子会社")));
	out.push_back(screen(human("projects", "register", "POST", "/v1/project-codes", "プロジェクトのコードを登録する",
		{body(text("code", 1, 32)), body(described(text("repo_path", 1, 1000), "Cc の機械の中の、リポジトリのフォルダ")), body_optional(text("project", 1, 64)), body_optional(text("repo_origin", 1, 1000))},
		Json{{"added_by", "webui"}})));
	std::vector<Input> change{in_path("target", 64), body_optional(text("code", 1, 32)), body_optional(text("project", 1, 64)), body_optional(text("repo_path", 1, 1000)),
		body_optional(nullable(text("repo_origin", 1, 1000)))};
	for (auto& field : toggles()) change.push_back(std::move(field));
	for (const char* name : {"deploy_notify", "deploy_notification", "release_notification"}) change.push_back(body_optional(json_value(name)));
	out.push_back(screen(human("projects", "update", "PATCH", "/v1/project-codes/:target", "プロジェクトの登録・審査の決まり・知らせの先を変える", std::move(change))));
	out.push_back(screen(human("projects", "remove", "DELETE", "/v1/project-codes/:code", "プロジェクトの登録を消す", {in_path("code", 64)})));
	out.push_back(screen(human("projects", "set-teams", "PUT", "/v1/project-codes/:code/team", "プロジェクトを持つチームを入れ替える", {in_path("code", 64), body(texts("team_ids", 0, 200, 200))})));
	out.push_back(screen(human("projects", "set-subsidiaries", "PUT", "/v1/project-codes/:code/subsidiary", "プロジェクトの関係会社を入れ替える", {in_path("code", 64), body(texts("subsidiary_ids", 0, 200, 200))})));
	out.push_back(screen(human("projects", "set-review-mode", "PUT", "/v1/project-codes/:code/revisor-workflow", "審査とリリースの進め方を変える", {in_path("code", 64), body(choice("workflow", {"revisor", "github"}))})));
	out.push_back(screen(human("projects", "set-issue-flow", "PUT", "/v1/project-codes/:code/github-issue-workflow", "GitHub の Issue から作業を始めるかを変える", {in_path("code", 64), body(flag("enabled"))})));
	out.push_back(screen(human("projects", "set-public-issues", "PUT", "/v1/project-codes/:code/public-issues", "採用したバグ報告を、だれでも見える所に出すかを変える", {in_path("code", 64), body(flag("enabled"))})));
	out.push_back(screen(read("projects", "review-tests", "/v1/project-codes/:code/revisor-tests", "審査で回すテストの一覧", {in_path("code", 64)})));
	out.push_back(screen(human("projects", "add-review-test", "POST", "/v1/project-codes/:code/revisor-tests", "審査で回すテストを足す",
		{in_path("code", 64), body(text("name", 1, 100)), body(text("command", 1, 260)), body_optional(text("cwd", 1, 1000)), body_optional(integer("timeout_ms", 1000, 60 * 60000)),
			body_optional(texts("kinds", 1, 7, 20)), body_optional(flag("runtime")), body_optional(flag("always"))})));
	out.push_back(screen(human("projects", "remove-review-test", "DELETE", "/v1/project-codes/:code/revisor-tests/:name", "審査で回すテストを消す", {in_path("code", 64), in_path("name", 100)})));
}

} // namespace

void add_screens_org(std::vector<Operation>& out) {
	add_departments(out);
	add_teams(out);
	add_people(out);
	add_subsidiaries(out);
	add_budget(out);
	add_bounty(out);
	add_management(out);
	add_projects(out);
}

} // namespace concordia::interfaces
