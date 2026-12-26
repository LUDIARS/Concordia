// Domain: gen5-flow
// 実装のジョブ (TS 版 application/implement-job.ts の C++ 版、CC-GEN5-DRIVE-09)。
// TS 版は Cc がセッションを起こしていた。C++ 版は作業をタスク台帳に積み、ランナーの結果を待つ (計画の決定 21)。
// - 積んだら cc:gen5-implement-started (ステップ 7 のシグナル) を積む
// - 済めば cc:gen5-implement-finished、精査で断られたら cc:gen5-implement-refused、失敗は cc:gen5-implement-failed
// - 台帳が答えを持たない (管制の再起動で消えた) ときは積み直す。作業ブランチは元の記録から決まるので同じ名前になる
#pragma once
#include "gen5/driver_ports.hpp"
#include "gen5/job_runner.hpp"
#include "gen5/task_port.hpp"

namespace concordia::gen5 {

inline constexpr const char* kImplementFinishedKind = "gen5-implement-finished";
inline constexpr const char* kImplementRefusedKind = "gen5-implement-refused";
inline constexpr const char* kImplementFailedKind = "gen5-implement-failed";

//結果を見に行く間隔と、配られないまま待つ上限
inline constexpr std::int64_t kImplementPollMs = 60'000;
inline constexpr std::int64_t kImplementWaitMaxMs = 24LL * 60 * 60'000;

//cc:gen5-actio-task の summary から Actio のタスク ID を読む (TS 版 readGen5ActioTaskId)
std::optional<std::string> read_actio_task_id(const std::string& summary);
//元の記録から決まる作業ブランチ (TS 版 gen5ImplementBranch)
std::string implement_branch(const std::string& origin_key);
std::string implement_brief(const std::string& project_code, const std::optional<std::string>& actio_task_id,
	const std::string& summary, const std::optional<std::string>& target, const std::string& branch);

struct ImplementJobDeps {
	const StageLedger* ledger = nullptr;
	EventWriter* writer = nullptr;
	TaskDistributor* tasks = nullptr;
	std::function<std::int64_t()> now;
	std::string provider = "claude";
};

class ImplementJob {
public:
	explicit ImplementJob(ImplementJobDeps deps);
	JobOutcome run(const Job& job, const EnabledProject& project);

private:
	void record(const EnabledProject& project, const std::string& kind, const std::string& origin_key,
		const std::optional<std::string>& target, const std::string& summary, const std::string& suffix = {});
	ImplementJobDeps deps_;
};

} // namespace concordia::gen5
