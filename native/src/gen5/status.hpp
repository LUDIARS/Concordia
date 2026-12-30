// Domain: gen5-flow
// Gen5 の流れの状態の判定 (純関数、spec/feature/gen5-flow-status.md CC-GEN5-STATUS-02/03/04)。
// TS 版 src/gen5-flow/domain/status.ts の写し。時刻は呼び手が渡す。
#pragma once
#include "gen5/project_code.hpp"
#include "gen5/steps.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::gen5 {

enum class StepState { Idle, Active, Stalled, NoSignal, Unknown };
const char* step_state_name(StepState state);

//ステップの証拠になった記録。受付台帳から作るものは seq が無い
struct Signal {
	std::optional<std::int64_t> seq;
	std::string source;
	std::string kind;
	std::string summary;
	std::int64_t observed_at = 0;
	std::int64_t received_at = 0;
};

struct StepView {
	StepId id = 1;
	std::string name;
	std::string owner;
	std::vector<std::string> signals;
	std::optional<Signal> last_event;
	StepState state = StepState::NoSignal;
	int stalled_after_minutes = 0;
};

struct StepsJudgment {
	std::optional<StepId> current_step;
	std::vector<StepView> steps;
};

//CC-GEN5-STATUS-02: 最後のシグナルから current_step と各ステップの state を決める
StepsJudgment judge_steps(const std::vector<StepDefinition>& steps, const std::vector<Signal>& signals, std::int64_t now_ms);

//変更列か受付台帳を読めなかったとき。空の成功 (no_signal) にしない
StepsJudgment unknown_steps(const std::vector<StepDefinition>& steps);

struct CycleView {
	int number = 0;
	std::int64_t started_at = 0;
};
//最後の cc:gen5-cycle から今の周回。無い・読めなければ nullopt
std::optional<CycleView> judge_cycle(const std::vector<Signal>& signals);

//再試遊の受付台帳の記録 (読み取りに要る列だけ)
struct MergeReturnFact {
	std::string status;
	std::string merge_commit_sha;
	std::string branch;
	std::optional<std::string> reason;
	std::int64_t observed_at = 0;
};
//CC-GEN5-STATUS-01: 受付台帳の最後の記録 → ステップ 8 のシグナル
std::vector<Signal> merge_return_signals(const std::optional<MergeReturnFact>& any, const std::optional<MergeReturnFact>& queued);

//CC-GEN5-STATUS-03: パスの :code → 登録コード。決まらなければ nullopt
std::optional<std::string> resolve_gen5_project_code(std::string_view raw, const std::vector<ProjectCodeCandidate>& registered);

//CC-GEN5-STATUS-03: 変更列に保存された project_code のうち、この登録コードに寄るもの (登録コード自身を含む。先に見た順)
std::vector<std::string> event_project_aliases(const std::string& code, const std::vector<std::string>& stored_codes,
	const std::vector<ProjectCodeCandidate>& registered);

enum class ServiceState { Running, Stopped, Crashed, Unknown, NotRegistered };
const char* service_state_name(ServiceState state);

struct ServiceView {
	std::string code;
	std::optional<std::string> name;
	ServiceState state = ServiceState::Unknown;
	std::vector<StepId> gen5_steps;
};

struct ExcubitorService {
	std::string code;
	std::optional<std::string> name;
	std::string state;
};

//CC-GEN5-STATUS-04: Excubitor の状態を Cc の語に写す
ServiceState gen5_service_state(std::string_view excubitor_state);
//CC-GEN5-STATUS-04: 表のサービスだけを表の順で返す。catalog に無ければ not_registered
std::vector<ServiceView> project_gen5_services(const std::vector<ServiceSteps>& table, const std::vector<ExcubitorService>& services);

} // namespace concordia::gen5
