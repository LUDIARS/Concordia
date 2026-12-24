// Domain: gen5-flow
// Gen5 の 8 ステップとシグナル、サービスの対応表 (spec/feature/gen5-flow-status.md CC-GEN5-STATUS-01/04)。
// TS 版 src/gen5-flow/domain/steps.ts の写し。シグナルは source:kind。
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::gen5 {

using StepId = int;	//1〜8

struct StepDefinition {
	StepId id = 1;
	std::string name;
	std::string owner;
	std::vector<std::string> signals;
	int stalled_after_minutes = 1440;
};

inline constexpr const char* kMergeReturnSource = "merge-return";
inline constexpr const char* kMergeObservedSignal = "merge-return:observed";
inline constexpr const char* kMergeQueuedSignal = "merge-return:queued";

//Cc 自身が積む Gen5 の記録
inline constexpr const char* kCcSource = "cc";
inline constexpr const char* kStageKind = "gen5-stage";
inline constexpr const char* kCycleKind = "gen5-cycle";
inline constexpr const char* kProposalKind = "gen5-proposal";
inline constexpr const char* kTriageKind = "gen5-triage";
inline constexpr const char* kRelayedKind = "gen5-relayed";
inline constexpr const char* kActioTaskKind = "gen5-actio-task";
inline constexpr const char* kImplementStartedKind = "gen5-implement-started";
inline constexpr const char* kReviewStartedKind = "gen5-review-started";
inline constexpr const char* kReviewVerdictKind = "gen5-review-verdict";
inline constexpr const char* kReplayStartedKind = "gen5-replay-started";

const std::vector<StepDefinition>& steps();
//どのステップのシグナルにもしない記録 (段階の切り替わりと周回そのもの)
const std::vector<std::string>& bookkeeping_signals();

struct ServiceSteps {
	std::string code;
	std::vector<StepId> steps;
};
//Excubitor の catalog コード → そのサービスが担うステップ
const std::vector<ServiceSteps>& services();

std::string signal_key(std::string_view source, std::string_view kind);

//シグナルが動かすステップ。2 つのステップにあるものは後のステップ。表に無い・段階と周回の記録は nullopt
std::optional<StepId> step_of_signal(std::string_view source, std::string_view kind);

} // namespace concordia::gen5
