// Domain: github-issue-workflow
// GitHub の Issue から作業を始める流れの判断 (TS 版 src/github/{issue-event,authorization,dispatch-state,tracker,publish}.ts の純関数。計画の P9-16)。
// Issue は誰でも書ける外の入力なので、判断できない物はすべて断る側へ倒す。
// Thread-safety: 関数は thread-safe
#pragma once
#include "pr/revisor_write.hpp"
#include "projects/registry.hpp"

#include <lapilli/json.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::github_issues {

using lapilli::json::Json;

inline constexpr std::array<std::string_view, 11> kStatuses = {"queued", "ready", "dispatching", "dispatch_unknown", "awaiting_approval", "running", "pr_submitted",
	"review_passed", "published", "skipped", "failed"};
bool is_status(std::string_view status);
bool is_terminal(std::string_view status);	//published・skipped・failed

//github_issue_runs の 1 行
struct Run {
	std::string id;
	std::string repo_origin;
	std::int64_t issue_number = 0;
	std::string issue_title;
	std::string issue_url;
	std::string label;
	std::string actor;	//ラベルを付けた人
	std::string issue_author;
	std::optional<std::string> issue_body_sha256;
	std::optional<std::string> project_code;
	std::string repo_path;
	std::string branch;
	std::string status;
	std::optional<std::string> delegation_run_id;	//C++ 版は "federation:<タスク ID>"
	std::optional<std::string> local_pr_id;
	std::optional<std::string> github_pr_url;
	std::optional<std::string> detail;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};
Json to_json(const Run& run);

struct Trigger {
	std::string repo_origin;
	std::int64_t issue_number = 0;
	std::string issue_title;
	std::string issue_body;
	std::string issue_url;
	std::string label;
	std::string actor;
	std::string issue_author;
};

//payload の名乗るリポジトリ。署名を確かめる前に、どの secret を使うかを選ぶためだけに読む
std::optional<std::string> claimed_repository(const Json& payload);
bool same_label(std::string_view a, std::string_view b);
struct Classification {
	std::optional<Trigger> trigger;
	std::string ignored;	//trigger が無いときの理由
};
Classification classify_event(const std::string& event, const Json& payload, const std::string& label);
std::string branch_name(std::int64_t issue_number, const std::string& title);

struct Verdict {
	enum class Kind { allow, needs_approval, reject };
	Kind kind = Kind::reject;
	std::string reason;	//断る理由の名前 (project_unregistered・project_opted_out)
	std::string detail;
	std::optional<projects::ProjectCodeRow> project;
};
//起票した人かラベルを付けた人のどちらかが、信頼する人の一覧に居れば allow。一覧が空なら全部が承認待ち
Verdict authorize(const std::vector<projects::ProjectCodeRow>& projects, const std::string& repo_origin, const std::string& actor, const std::string& issue_author,
	const std::vector<std::string>& trusted_actors);

std::string body_sha256(const std::string& body);
//run を作ったときの配送と同じ物か (本文を置き直してよいか)
bool is_same_trigger(const Run& run, const Trigger& trigger);

inline constexpr std::int64_t kRecoveryGraceMs = 5 * 60 * 1000;

struct TransitionInput {
	const Run& run;
	std::string task_status;	//completed・failed・動いている間と分からないときは空
	std::string task_error;
	std::optional<pr::LocalPrSummary> local_pr;
	bool stored_body_verified = false;
	std::int64_t now = 0;
};
struct Transition {
	enum class Kind { wait, mark, publish };
	Kind kind = Kind::wait;
	std::string status;
	std::optional<std::string> detail;
	std::optional<std::string> local_pr_id;
	std::string notify;	//Issue へのコメント: skipped・failed・空
};
Transition decide(const TransitionInput& input);

bool is_review_passed(const pr::LocalPrSummary& local_pr);
//run の審査の対象そのものか (リポジトリ・枝・結び付けた ID)
bool is_review_target(const Run& run, const pr::LocalPrSummary& local_pr);
std::optional<pr::LocalPrSummary> find_local_pr(const Run& run, const std::vector<pr::LocalPrSummary>& local_prs);

} // namespace concordia::github_issues
