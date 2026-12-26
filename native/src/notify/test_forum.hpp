// Domain: chat-platforms
// 審査の掲示 (Test Forum) の同期の中身 (計画の決定 45、P7i)。TS 版 src/discord/test-forum-reconcile.ts (候補・指紋・突き合わせ)、
// test-forum-labels.ts の checkStatusLabel、test-forum-status-tags.ts (状態のタグ)、test-forum-discord.ts の本文・スレッド名の写し。
// Revisor の open な local PR 1 件 = Discord Forum の投稿 1 件。審査が進んだら作り直さず編集し、状態のタグを付け替え、
// 決着の遷移 (待ち・開始・通過・失敗・人間判断) をスレッドへ知らせる。候補から消えたら終局 (マージ・取り下げ) を確かめて閉じる。
// TS 版から写さないもの:
//   - テスト・QA のセッション (起動・終了・人の投稿の注入) とメンションの解決 (セッションの記録から引く)。Cc は LLM のセッションを起こさない
//   - 操作面 (テスト開始・マージのボタン) の描画と、審査レポートのスレッドへの投稿 (P7j)。表示済みの操作面を外す clearControls は写す
#pragma once
#include "notify/test_surfaces.hpp"
#include "pr/test_workflow.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

//TS 版 TestForumCandidate (mentionUserIds は常に空なので持たない)
struct TestForumCandidate {
	std::string repo_origin;
	double pr_number = 0;
	std::string pull_request_id;
	std::string title;
	std::optional<std::string> url;
	std::string head_branch;
	std::string head_sha;
	std::string repo_root_path;
	std::optional<std::string> worktree_path;
	std::string check_status;
	std::optional<std::string> session_id;
	std::optional<pr::LocalPrDetail> detail;
	std::string content_hash;
};
//TS 版の候補を JSON にした形 (mentionUserIds は [])
lapilli::Json candidate_json(const TestForumCandidate& candidate);

//TS 版 TestForumTerminalPr
struct TestForumTerminal {
	std::optional<std::string> pull_request_id;
	std::optional<int> review_report_version;
	std::string repo_origin;
	double pr_number = 0;
	std::string status;	//merged | closed
	std::optional<std::string> merge_commit_sha;
};
TestForumTerminal terminal_of(const pr::TerminalLocalPr& pr);

//TS 版 buildTestForumCandidates (指紋は {title, headSha, checkStatus, detail} の JSON.stringify の sha256)
std::vector<TestForumCandidate> build_test_forum_candidates(const std::vector<pr::OpenLocalPr>& prs);

//---- 語・タグ・本文 ----
//TS 版 checkStatusLabel
std::string check_status_label(const std::string& check_status, const std::optional<std::string>& decision_state);

inline const std::vector<std::string>& test_forum_status_tag_names() {
	static const std::vector<std::string> names = {"審査中", "審査失敗", "人間判断", "マージOK", "テストOK"};
	return names;
}
std::vector<std::string> desired_test_forum_status_tags(const std::string& check_status, bool mergeable);

struct ForumTag {
	std::string id;
	std::string name;
};
//Cc の状態タグだけを置き換え、手動のタグは残す。要るタグが無ければ `Test Forum status tag is unavailable: <名前>`
std::vector<std::string> reconcile_test_forum_tag_ids(const std::vector<ForumTag>& available, const std::vector<std::string>& applied,
	const std::string& check_status, bool mergeable);

//TS 版 threadName・starterContent・statusChangeMessage・mergedMessage
std::string test_forum_thread_name(const TestForumCandidate& candidate);
std::string test_forum_starter_content(const TestForumCandidate& candidate);
std::string test_forum_status_change_message(const TestForumCandidate& candidate);
std::string test_forum_merged_message(double pr_number);

//---- 突き合わせ ----
//Discord 側の口 (TS 版 TestForumSurfaceAdapter のうち写す分)。失敗は投げる
struct TestForumAdapter {
	std::function<std::string(const TestForumCandidate&)> create;	//スレッドの ID
	std::function<void(const TestSurfaceRow&, const TestForumCandidate&)> update;
	std::function<void(const TestSurfaceRow&)> clear_controls;	//空なら外さない
	std::function<void(const TestSurfaceRow&, const TestForumCandidate&)> post_status_change;
	std::function<void(const TestSurfaceRow&, const TestForumTerminal&)> post_merged;
	std::function<void(const TestSurfaceRow&, const std::string& reason)> close;
	//---- P7j (空なら出さない) ----
	//審査レポートをスレッドへ届ける (受領は台帳)
	std::function<void(const TestSurfaceRow&, const TestForumCandidate&)> post_review_report;
	//操作面を描き、その投稿の ID を返す
	std::function<std::string(const TestSurfaceRow&)> render;
	//描いた操作面を今の状態で描き直す
	std::function<void(const TestSurfaceRow&)> refresh_controls;
};

struct TestForumReconcileInput {
	std::vector<TestForumCandidate> candidates;
	std::vector<TestForumTerminal> terminals;
	//終局した PR の詳細 (空なら終局の一覧が読めない扱いはせず、候補から消えた投稿をそのまま閉じる。TS 版の getTerminalDetail 省略と同じ)
	std::function<pr::LocalPrDetail(const std::string& pull_request_id)> terminal_detail;
	TestSurfaceRepository* surfaces = nullptr;
	TestForumAdapter adapter;
	std::function<bool(const std::string& repo_origin)> in_scope;	//空なら全件が範囲 (本社)
	std::function<void(const std::string&)> warn;
};

struct TestForumReconcileResult {
	int scanned = 0;
	int kept = 0;
	int updated = 0;
	int created = 0;
	int closed = 0;
	int failed = 0;
};
lapilli::Json reconcile_result_json(const TestForumReconcileResult& result);

TestForumReconcileResult reconcile_test_forum(TestForumReconcileInput input);

} // namespace concordia::notify
