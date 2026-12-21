// local PR の提出 (P7e)。TS 版の次の写し:
//   - src/pr/local-pr-submission.ts の planLocalPrSubmission・describe・submitSessionLocalPr
//     (task md からの本文と、出元のチャットへのリンクはセッションに由来するので写さない。セッション無しの提出だけ)
//   - src/pr/submission-reconcile.ts (結果の分からない失敗の後に、Revisor にできた PR を照合する)
//   - src/pr/branch-commits.ts (base..branch のコミットの件名)
//   - src/pr/direct-submission.ts (repo_path とブランチの直指定。workspace roots の中だけ)
//   - src/admin/workspace-settings.ts・src/config/workspace-roots.ts の workspace roots の読み取り
// 提出が成り立った (status open) ときは on_review_submitted に知らせる (Gen5 の送り手の review_submitted。決定 39)。
#pragma once
#include "pr/revisor_write.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::pr {

// ---- 提出の判断 (planLocalPrSubmission) ----

struct LocalPrPlanInput {
	std::optional<std::string> repository;
	std::optional<std::string> branch;
	std::optional<std::string> session_id;
	std::vector<RepositoryRegistration> registrations;
	std::vector<LocalPrSummary> open_pull_requests;
	bool has_commits = false;
	bool fast_lane = false;
};

struct LocalPrPlan {
	std::string kind;	//submit | skip | retry | promote
	std::string reason;	//skip のとき: no_branch | on_base_branch | repository_not_registered | no_commits | already_open
	std::string pull_request_id;	//retry / promote
	std::string repository;	//submit
	std::string head_ref;
	std::string base_ref;
};

LocalPrPlan plan_local_pr_submission(const LocalPrPlanInput& input);
lapilli::Json local_pr_plan_json(const LocalPrPlan& plan);

// ---- 題と本文 (describe。セッションの task md は写さない) ----

inline constexpr std::size_t kMaxPrContentLength = 65536;
inline constexpr std::size_t kMaxPrTitleLength = 200;

struct PrDescription {
	std::string title;
	std::string body;
};

PrDescription describe_local_pr(const std::vector<std::string>& commits, const std::optional<std::string>& session_id,
	const std::optional<std::string>& pr_content);

// ---- 結果の分からない失敗 (submission-reconcile.ts) ----

bool is_inconclusive_submission_error(const std::exception& error);

// ---- 提出 (submitSessionLocalPr) ----

struct SubmissionLog {
	std::function<void(const std::string& message, const lapilli::Json& fields)> info;
	std::function<void(const std::string& message, const lapilli::Json& fields)> warn;
};

struct LocalPrSubmissionDeps {
	LocalPrGateway revisor;
	std::function<std::vector<std::string>(const std::string& repo_path, const std::string& base_ref, const std::string& branch)> list_branch_commits;
	//提出が成り立った (status open) PR の知らせ。失敗は提出の結果を変えない
	std::function<void(const LocalPrSummary& pull_request, const std::string& repo_path)> on_review_submitted;
	SubmissionLog log;
};

struct LocalPrSubmissionRequest {
	std::optional<std::string> session_id;
	std::string repo_path;
	std::optional<std::string> repository;
	std::optional<std::string> branch;
	std::optional<std::string> pr_content;
	bool fast_lane = false;
};

struct LocalPrSubmissionResult {
	bool submitted = false;
	bool resubmitted = false;
	std::optional<LocalPrSummary> pull_request;
	std::string reason;	//submitted でも resubmitted でもないとき (SkipReason | error)
	std::optional<std::string> detail;
};

//TS 版の応答の形 ({submitted, pullRequest} / {submitted:false, resubmitted:true, pullRequest} / {submitted:false, reason[, detail]})
lapilli::Json local_pr_submission_json(const LocalPrSubmissionResult& result);

LocalPrSubmissionResult submit_local_pr(const LocalPrSubmissionDeps& deps, const LocalPrSubmissionRequest& request);

// ---- git (branch-commits.ts・direct-submission.ts) ----

//git -C <cwd> <args...> の標準出力 (前後の空白を除く)。失敗は throw
using GitRun = std::function<std::string(const std::string& cwd, const std::vector<std::string>& args)>;
GitRun git_cli_runner(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

bool is_safe_git_ref(const std::string& ref);
std::vector<std::string> list_branch_commits(const GitRun& git, const std::string& repo_path, const std::string& base_ref,
	const std::string& branch);

// ---- workspace roots ----

//TS 版 dedupeWorkspaceRoots (env の既定) と cleanRoots (schema_meta の値)
std::vector<std::string> dedupe_workspace_roots(const std::vector<std::string>& roots);
std::vector<std::string> clean_workspace_roots(const std::vector<std::string>& roots);
//schema_meta の admin.workspace_roots → admin.workspace_root → env の既定 (CONCORDIA_WORKSPACE_ROOT・CONCORDIA_WORKSPACE_ROOTS・LUDIARS_ROOT)
std::vector<std::string> resolve_workspace_roots(lapilli::sqlite::Database* db, const std::function<std::optional<std::string>(const char*)>& env);
//realpath で比べる (どちらかが無ければ外)
bool is_within_workspace(const std::string& path, const std::vector<std::string>& roots);

// ---- 受け入れの証拠 (harness/reliability/code-acceptance.ts の inspectCodeAcceptance の入口) ----

//変更の対象になるソース (テスト・仕様・契約を除く)
bool is_acceptance_source(const std::string& path);
//受け入れの証拠を求めるプロジェクト (ddd・tests_required・ontime_tests_required) の提出で呼ぶ。C++ 版はテストの対応表を読まないので、
//main からの変更 (コミット済み・作業中・未追跡) にソースがあれば、TS 版が証拠を確かめられないときと同じ文で止める。
//ソースが無ければ (文書だけの変更) nullopt。git が失敗したとき・期待したブランチでないときも止める
std::optional<std::string> code_acceptance_gap(const GitRun& git, const std::string& repo_path, const std::optional<std::string>& expected_branch);

// ---- 直指定の提出 (direct-submission.ts) ----

struct DirectLocalPrRequest {
	std::string repo_path;
	std::optional<std::string> branch;
	std::optional<std::string> session_id;
	std::optional<std::string> pr_content;
	bool fast_lane = false;
};

struct DirectLocalPrDeps {
	LocalPrSubmissionDeps submission;
	std::function<std::vector<std::string>()> workspace_roots;
	GitRun git;
	//TS 版 bootstrap の inspectCodeAcceptance の代わり。nullopt なら通す、文字列なら "code_acceptance_incomplete: <文>" で止める
	std::function<std::optional<std::string>(const std::string& repo_path, const std::optional<std::string>& repo_origin)> acceptance_gap;
};

LocalPrSubmissionResult submit_direct_local_pr(const DirectLocalPrDeps& deps, const DirectLocalPrRequest& request);

} // namespace concordia::pr
