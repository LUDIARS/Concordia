// Domain: federation
// 管制がランナーへタスクを配る判断 (SPEC-FED-TASK-ASSIGN、TS 版 task-assignment-policy.ts の写し)。純関数だけを置く。
// - 管制は LLM を動かさない。ここでの判断は表引き・数値比較・状態遷移だけ (CC-TASK-INV-01)
// - 1 つのタスクに有効な貸出は 1 つだけ。結果を受け付けるのは貸出の持ち主だけ (CC-TASK-INV-03)
// - 未信頼の入力は組織が置く専用ランナーにだけ渡す (CC-TASK-INV-06)
// - 個人情報の作業は、人の承認の印が無ければ個人のランナー (Nexus) に渡さない。渡しても Nexus が断り、断られた作業は同じランナーへ二度と行かない
// 契約 (contract) は配り先のランナーの種類 (管制が確かめたもの) で決まる (2026-12-14 利用者の決定「個人契約にする」、
// 本部レビュー §8.4): 個人のランナー (Nexus) へは持ち主の個人のサブスク (subscription)、組織の専用ランナーへは組織キー (org-key)。
// ランナーがその契約を claim で申告していなければ配らない。計画の決定 24
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::federation {

enum class TaskContract { OrgKey, Subscription };
enum class TaskStage { Review, Work };
//後ろほど上位
enum class TaskDataClass { Public, Internal, Confidential, CustomerData, PersonalData };
enum class RunnerKind { Personal, OrgDedicated };
enum class TaskVerdict { Proceed, AlreadyDone, NeedsHuman, Reject };
enum class TaskOutcome { Done, Failed, Declined };
enum class AssignmentState { Queued, Leased, Done, Failed, NeedsHuman, Rejected };
//人が承認した範囲 (nexus-cc-intake 第 10 章)。知らない値は Other と同じに扱う
enum class ApprovalScope { Irreversible, Data, Cost, Public, Secret, Product, Other };
enum class RunnerIneligibleReason { Disconnected, Full, Provider, Project, Contract, DataClass, UntrustedNeedsDedicated, ApprovalRequired };
enum class ResultRejectReason { NotHolder, Expired, UnknownAssignment };

std::string_view name_of(TaskContract value);
std::string_view name_of(TaskStage value);
std::string_view name_of(TaskDataClass value);
std::string_view name_of(RunnerKind value);
std::string_view name_of(TaskVerdict value);
std::string_view name_of(TaskOutcome value);
std::string_view name_of(AssignmentState value);
std::string_view name_of(RunnerIneligibleReason value);
std::string_view name_of(ResultRejectReason value);
std::string_view name_of(ApprovalScope value);
std::optional<ApprovalScope> parse_approval_scope(std::string_view text);

std::optional<TaskContract> parse_contract(std::string_view text);
std::optional<TaskStage> parse_stage(std::string_view text);
std::optional<TaskDataClass> parse_data_class(std::string_view text);
std::optional<RunnerKind> parse_runner_kind(std::string_view text);
std::optional<TaskVerdict> parse_verdict(std::string_view text);
std::optional<TaskOutcome> parse_outcome(std::string_view text);

int data_class_rank(TaskDataClass value);

//配り先の種類で決まる契約。個人のランナーは個人のサブスク、組織の専用ランナーは組織キー
TaskContract contract_for(RunnerKind kind);

struct AssignableTask {
	std::string task_id;
	TaskStage stage = TaskStage::Review;
	std::string project;
	std::string provider;
	TaskDataClass data_class = TaskDataClass::Internal;
	bool untrusted_input = false;
	bool approved = false;	//人の承認の印が付いている
};

//管制から見たランナーの能力 (claim の申告と、管制が確かめた種類)
struct RunnerCapability {
	std::string runner_id;
	RunnerKind kind = RunnerKind::Personal;
	bool connected = true;
	int active = 0;
	int capacity = 0;
	std::vector<std::string> providers;
	std::vector<std::string> projects;
	std::vector<TaskContract> contracts;
	TaskDataClass data_class_max = TaskDataClass::Public;
};

//引き受けられなければ最初に当たった理由
std::optional<RunnerIneligibleReason> runner_ineligibility(const AssignableTask& task, const RunnerCapability& runner);
//引き受けられるランナーのうち、引き受け中が少ない順、同じなら runner_id の昇順で 1 つ (CC-TASK-INV-08)
std::optional<RunnerCapability> select_runner(const AssignableTask& task, const std::vector<RunnerCapability>& runners);

inline constexpr std::int64_t kTaskLeaseMs = 5 * 60'000;
inline constexpr int kTaskMaxAttempts = 3;

struct SettledLease {
	std::string assignment_id;
	std::string runner_id;
	bool operator==(const SettledLease&) const = default;
};

struct AssignmentRecord {
	std::string task_id;
	AssignmentState state = AssignmentState::Queued;
	//最後に貸し出した貸出と持ち主 (貸し出すたびに新しくする)
	std::optional<std::string> assignment_id;
	std::optional<std::string> runner_id;
	std::optional<std::int64_t> lease_expires_at;
	int attempts = 0;
	//結果を受け付けた貸出 (再送を重複として扱うため)
	std::optional<SettledLease> settled;
	bool result_unknown = false;	//渡した後に返事が途絶えた。終わったのか途中なのか分からないので、渡し直さず人へ返す (needs-human)
	bool operator==(const AssignmentRecord&) const = default;
};

AssignmentRecord new_assignment_record(std::string task_id);

struct LeaseInput {
	std::string assignment_id;
	std::string runner_id;
	std::int64_t now = 0;
	std::int64_t lease_ms = kTaskLeaseMs;
};

//待ち行列の行だけ貸し出す
std::optional<AssignmentRecord> grant_lease(const AssignmentRecord& record, const LeaseInput& input);
//持ち主で期限内のときだけ延ばす。延ばせなければ nullopt (ランナーは作業を止める)
std::optional<AssignmentRecord> renew_lease(const AssignmentRecord& record, const LeaseInput& input);

struct ResultInput {
	std::optional<TaskVerdict> verdict;	//どちらか一方
	std::optional<TaskOutcome> outcome;
	static ResultInput of(TaskVerdict v) { return {v, std::nullopt}; }
	static ResultInput of(TaskOutcome o) { return {std::nullopt, o}; }
};

struct ResultDecision {
	bool accepted = false;
	bool duplicate = false;
	std::optional<AssignmentRecord> next;	//accepted かつ duplicate でないときだけ
	std::optional<ResultRejectReason> reason;	//accepted でないときだけ
};

//期限内の持ち主からだけ受け付け、受け付け済みの再送は重複として台帳を変えない。
//期限の後でも、渡し直していなければ、持ち主の「終わった」「失敗した」は受け付ける (不明のままにしない)
ResultDecision decide_result(const AssignmentRecord& record, std::string_view assignment_id, std::string_view runner_id,
	std::int64_t now, const ResultInput& result);

//届けられなかった貸出を待ち行列へ戻す。上限回数に達したものは失敗
AssignmentRecord return_undelivered(const AssignmentRecord& record);
//期限切れの貸出は、結果が不明なまま人へ返す (二重に動かさない)。期限内の行は変えない
AssignmentRecord expire_lease(const AssignmentRecord& record, std::int64_t now);

} // namespace concordia::federation
