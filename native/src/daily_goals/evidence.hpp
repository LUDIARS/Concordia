// Domain: daily-goal-run
// 証跡の収集 (TS 版 src/daily-goal-run/evidence.ts)。commit・GitHub の PR の記録・Revisor の local PR・Actio のタスクの状態を読むだけ。
// 読めなかった情報源は unavailable に入れ、空の成功にしない (CC-DG-INV-03)。
//   - commit は Cc の機械にある、プロジェクトの repo のローカル branch 全体から取る。個人の PC にだけある commit は見えない
//   - 考える仕事を環境に委託しているときは、管制の機械に作業コピーが無いので、commit は環境のワーカーに読ませる (GitLog)
//   - 旧方式で専用セッションに結び付いたゴールは、Cc (C++) がセッションの記録を持たないので commit を未取得にし、PR はセッションの ID で引く
// Thread-safety: 渡された口と同じ
#pragma once
#include "daily_goals/domain.hpp"

#include <functional>

namespace concordia::daily_goals {

struct EvidencePr {
	std::string repo_origin;
	std::int64_t number = 0;
	std::string state;
	std::string review_state;
	std::int64_t updated_at = 0;	//秒かミリ秒
	std::string title;
};
struct EvidenceLocalPr {
	std::string id;
	double number = 0;
	std::string status;
	std::string check_status;
	std::string title;
	std::string updated_at;	//ISO 8601
};

//失敗は投げる
struct EvidencePorts {
	std::function<std::string(const std::string& repo_path, const std::vector<std::string>& args)> git;	//標準出力
	std::function<std::optional<std::string>(const std::string& repo_path)> repo_origin;	//登録簿の origin。無ければ nullopt
	std::function<std::vector<EvidencePr>(const std::string& repo_origin)> prs_by_repo;
	std::function<std::vector<EvidencePr>(const std::string& session_id)> prs_by_session;
	std::function<std::vector<EvidenceLocalPr>(const std::string& repo_origin)> local_prs;
	std::function<std::string(const std::string& repo_path, const std::string& task_id)> task_status;	//pending・delegated・done・cancelled
};

//環境の PC で読んだ git の記録。ok でなければ読めなかった
struct GitLog {
	bool ok = false;
	std::string out;
};

std::vector<EvidenceItem> parse_commit_log(const std::string& output);
std::vector<EvidenceItem> pr_evidence(const std::vector<EvidencePr>& rows, std::int64_t since);
std::vector<std::string> commit_log_args(std::int64_t since);
//登録 (since) から後の証跡。git を渡せばそれを使い、渡さなければ ports.git で読む
Evidence collect_evidence(const EvidencePorts& ports, const Goal& goal, std::int64_t since, const GitLog* git = nullptr);

//git -C <repo> <args>。15 秒・1 MB まで。失敗は投げる
std::string run_git(const std::string& repo_path, const std::vector<std::string>& args);

} // namespace concordia::daily_goals
