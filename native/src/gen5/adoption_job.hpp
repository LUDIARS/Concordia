// Domain: gen5-flow
// 採用のジョブ (TS 版 src/gen5-flow/application/adoption-job.ts の写し、CC-GEN5-DRIVE-05)。
// Conflux の採用 (cf:adoption) から Actio のタスクを作り、cc:gen5-actio-task (ステップ 7 の元) を積む。
// 紐付けが無い・1 つに決まらないときは理由を cc:gen5-actio-task-failed に残して終える (ループは止めない、人の作業を待たない)。
// Actio に届かないときだけ、回数つき (10 回まで) で間を空けてやり直す。
#pragma once
#include "gen5/driver_ports.hpp"
#include "gen5/job_runner.hpp"

namespace concordia::gen5 {

inline constexpr const char* kActioTaskFailedKind = "gen5-actio-task-failed";
inline constexpr int kAdoptionMaxAttempts = 10;

struct AdoptionJobDeps {
	const StageLedger* ledger = nullptr;
	EventWriter* writer = nullptr;
	ActioTaskWriter* actio = nullptr;
};

class AdoptionJob {
public:
	explicit AdoptionJob(AdoptionJobDeps deps);
	JobOutcome run(const Job& job, const EnabledProject& project);

private:
	AdoptionJobDeps deps_;
};

} // namespace concordia::gen5
