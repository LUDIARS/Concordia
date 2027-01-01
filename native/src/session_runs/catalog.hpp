// Domain: session-runs
// 人が登録するワークフローの版と起動先、依頼が登録の範囲に入るかの判定 (spec/feature/session-runs.md 第 5.1・9 章)。
// 範囲に無い値は断る。近い項目には読み替えない (CC-RUN-INV-09)。上限の数に既定値は無い。
// Thread-safety: 値と純関数だけ。
#pragma once
#include "session_runs/contract.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::session_runs {

//鍵を出せない理由。依頼元にそのまま返す
enum class Denial {
	NotOwnerRequest,
	WorkflowNotRegistered,
	WorkflowDisabled,
	WorkflowVersionMismatch,
	WorkflowDefinitionMismatch,
	StoppedAfterFailures,
	OperationOutOfScope,
	NeedsHumanDecision,
	ProfileOutOfScope,
	TargetOutOfScope,
	InputOutOfScope,
	TargetNotRegistered,
	TargetNotVerified,
	NotCloudEligible,	//クラウドへ出してよい証拠 (委託条件) が登録に無い
	UsageLimit,
	SameRequestActive,
	SameRequestUnknown,
	ConcurrencyLimit,
	DailyLimit,
};
std::string_view name_of(Denial value);

struct Operation {
	std::string service;
	std::string operation;
	Kind kind = Kind::OneShot;
	std::vector<std::string> profiles;
	std::vector<std::string> targets;
	std::vector<std::string> input_keys;
	std::vector<std::string> text_keys;	//input_keys のうち、長い文を入れてよい欄
	std::map<std::string, std::string> requirements;	//能力の欄。executableSha256 は必ずある
	std::int64_t time_limit_ms = 0;
	std::int64_t cleanup_ms = 0;
	bool automatic = false;	//人の判断を挟まずに進めてよいか
	bool cloud_eligible = false;	//委託条件の証拠が登録にある
};

struct Limits {
	std::int64_t max_concurrent = 0;
	std::int64_t max_per_day = 0;
	std::int64_t max_consecutive_failures = 0;
};

struct Workflow {
	std::string id;
	std::string name;	//人が付けた名前
	std::string version;
	std::string definition_hash;
	std::vector<Operation> operations;
	Limits limits;
	[[nodiscard]] const Operation* find(std::string_view service, std::string_view operation) const;
};

//起動先の種類。クラウドのセッションか、ワーカー用 Cc のある環境か (spec/feature/session-run-relay.md)
enum class Provider { ClaudeCloud, Worker };
std::string_view name_of(Provider value);
std::optional<Provider> parse_provider(std::string_view text);

//起動先。鍵の値を LLM に見せずに渡せるかは人が確かめる
struct TargetForm {
	std::string id;
	Provider provider = Provider::ClaudeCloud;
	std::string environment_id;	//クラウドの環境の番号、またはワーカーのサービスの名前
	std::string launcher_site;	//起動してよい拠点
	std::optional<std::string> relay_worker;	//クラウドだけ。結果を GitHub の枝から取り次ぐワーカーの名前 (spec/feature/run-branch.md)
};

struct WorkflowState {
	bool enabled = false;
	std::int64_t failures = 0;	//続けて失敗した数
};
struct TargetState {
	Provider provider = Provider::ClaudeCloud;
	bool verified = false;
	bool blocked = false;	//使用量の上限で止めている
};

//登録の範囲と状態だけで決まる分。同時数・1 日の数・同じ依頼は台帳が確かめる。current は今の版、無ければ登録なし
std::optional<Denial> scope_denial(const Submission& submission, const Workflow* current, const WorkflowState& state);
//operation は、登録に無ければ nullptr (範囲の側で先に断る)
std::optional<Denial> target_denial(const std::optional<TargetState>& target, const Operation* operation);

//本文は登録した形のまま DB に残し、読むときも同じ検査を通す
nexus::Parsed<Workflow> parse_workflow(std::string_view text);
nexus::Parsed<TargetForm> parse_target(std::string_view text);

} // namespace concordia::session_runs
