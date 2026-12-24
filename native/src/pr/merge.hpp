// Domain: governance
// local PR のマージと取り下げの判断 (P7e)。TS 版の次の写し:
//   - src/pr/project-merge-authorization.ts (対象 PR が Concordia の管理下のプロジェクトのものか)
//   - src/pr/revisor-merge-confirm.ts (対象の 1 件と「既にマージ済みか」の読み直し。読めなければ未マージ扱い)
//   - src/api/prs.ts の POST /v1/prs/local/:id/merge・/close の手順と応答の本文
//   - src/pr/local-pr-merge.ts (Discord などの指示者を名簿と持ち主で確かめてマージする口。P7j が使う)
// TS 版は「セッションの直近の人間の指示者」を要求者にする。C++ 版はセッションを持たないので、要求者は HTTP の文脈 (admin token か
// 持ち主の SSO) から呼ぶ側 (http/revisor_write_routes) が決めて渡す。セッションの記録 (pr-merged / pr-closed) は無く、監査はログに残す。
#pragma once
#include "pr/revisor_write.hpp"
#include "staff/authorization.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::pr {

// ---- プロジェクトの範囲 (project-merge-authorization.ts) ----

struct ProjectMergeAuthorization {
	bool allowed = false;
	std::string project;	//allowed のとき owner/repo
	std::string via;	//project_codes | team_repos
	std::string reason;	//local_pr_repo_unknown | project_not_registered
	std::string detail;
};

//owner/repo・https://github.com/・git@github.com: の形だけを受け、owner/repo に直す ("." と ".." の部分は断る)
std::optional<std::string> normalize_merge_project(const std::optional<std::string>& repository);

ProjectMergeAuthorization decide_project_merge_authorization(const std::optional<std::string>& local_pr_repository,
	const std::function<bool(const std::string&)>& is_registered_project, const std::function<bool(const std::string&)>& is_team_repo);

// ---- 対象の読み直し (revisor-merge-confirm.ts) ----

//読めなければ nullopt (fail closed)
std::optional<LocalPrTarget> find_local_pr_by_id(const std::function<std::optional<LocalPrTarget>(const std::string&)>& get_local_pr,
	const std::string& id);
bool is_already_merged(const std::function<std::optional<LocalPrTarget>(const std::string&)>& get_local_pr, const std::string& id);

// ---- 口の手順 (api/prs.ts) ----

//HTTP の文脈から決めた要求者
struct LocalPrRequester {
	std::string actor;	//admin-token | web:<org>:<user>
};

struct LocalPrActionDeps {
	std::function<std::optional<LocalPrTarget>(const std::string&)> get_local_pr;
	std::function<void(const std::string&)> merge;
	std::function<void(const std::string&, const std::optional<std::string>&)> close;
	std::function<bool(const std::string&)> is_registered_project;
	std::function<bool(const std::string&)> is_team_repo;
	//監査 (TS 版のセッションの記録の代わり)。level は info | warn
	std::function<void(const std::string& level, const std::string& message, const lapilli::Json& fields)> log;
};

struct LocalPrActionResult {
	int status = 200;
	lapilli::Json body;
};

inline constexpr std::size_t kMaxCloseReasonLength = 500;

//POST /v1/prs/local/:id/merge の認可の後ろ (対象の範囲 → 既にマージ済みか → マージ → 失敗の分け方)
LocalPrActionResult run_local_pr_merge(const LocalPrActionDeps& deps, const std::string& local_pr_id, const LocalPrRequester& requester,
	const std::optional<std::string>& session_id);
//POST /v1/prs/local/:id/close の認可の後ろ
LocalPrActionResult run_local_pr_close(const LocalPrActionDeps& deps, const std::string& local_pr_id, const LocalPrRequester& requester,
	const std::optional<std::string>& session_id, const std::optional<std::string>& reason);

//取り下げの理由 (前後の空白を除き 500 文字まで。空なら nullopt)。文字は UTF-16 の単位で数える (TS 版 slice)
std::optional<std::string> normalize_close_reason(const lapilli::Json& reason);

// ---- 指示者を確かめてマージする口 (local-pr-merge.ts) ----

inline constexpr const char* kLocalPrMergeFailureDetail = "Revisor local PR merge failed";

struct LocalPrMergeRequest {
	std::string local_pr_id;
	std::string session_id;
	staff::Platform platform = staff::Platform::discord;
	std::string user_id;
	std::string source;
};

struct LocalPrMergeResult {
	bool merged = false;
	std::optional<staff::StaffRole> role;
	std::string reason;	//not_authorized | merge_failed
	std::string detail;
};

struct LocalPrMergeDeps {
	std::function<std::optional<staff::StaffRole>(staff::Platform, const std::string&)> role_of;
	staff::InputAuthorityResolver input_authority;
	std::function<void(const std::string&)> merge;
	std::function<void(const lapilli::Json& audit)> audit;
	std::function<void(const std::string&)> log_error;
};

LocalPrMergeResult merge_local_pr_for_requester(const LocalPrMergeDeps& deps, const LocalPrMergeRequest& request);

} // namespace concordia::pr
