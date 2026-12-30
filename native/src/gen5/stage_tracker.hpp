// Domain: gen5-flow
// 段階の切り替わりと周回を変更列へ積む (TS 版 application/stage-tracker.ts の写し、CC-GEN5-DRIVE-02)。
// 前の段階と周回番号は最後に積んだ cc:gen5-stage / cc:gen5-cycle から読む (別表を持たない)。
// 記録のキーは元の出来事から決まるので、同じ元の出来事を 2 度渡しても二重に積まない。
// 呼び手 (Driver) が 1 本の列で順に呼ぶ前提。
#pragma once
#include "gen5/cycle.hpp"
#include "gen5/driver_ports.hpp"

namespace concordia::gen5 {

struct StageObservation {
	std::string origin_key;
	std::string project_code;
	std::string source;
	std::string kind;
};

struct StageResult {
	std::optional<StepId> step;
	std::optional<StageChange> stage;
	std::optional<int> cycle;
};

class StageTracker {
public:
	StageTracker(const StageLedger& ledger, EventWriter& writer) : ledger_(ledger), writer_(writer) {}
	StageResult observe(const StageObservation& observation);

private:
	const StageLedger& ledger_;
	EventWriter& writer_;
};

} // namespace concordia::gen5
