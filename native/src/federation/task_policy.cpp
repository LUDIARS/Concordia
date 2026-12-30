// Domain: federation
#include "federation/task_policy.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace concordia::federation {

namespace {

template <typename E, std::size_t N>
std::optional<E> parse_from(const std::array<std::pair<E, std::string_view>, N>& table, std::string_view text) {
	for (const auto& [value, name] : table) {
		if (name == text) return value;
	}
	return std::nullopt;
}

template <typename E, std::size_t N>
std::string_view name_from(const std::array<std::pair<E, std::string_view>, N>& table, E value) {
	for (const auto& [v, name] : table) {
		if (v == value) return name;
	}
	return "";
}

constexpr std::array<std::pair<TaskContract, std::string_view>, 2> kContracts{{{TaskContract::OrgKey, "org-key"}, {TaskContract::Subscription, "subscription"}}};
constexpr std::array<std::pair<TaskStage, std::string_view>, 2> kStages{{{TaskStage::Review, "review"}, {TaskStage::Work, "work"}}};
constexpr std::array<std::pair<TaskDataClass, std::string_view>, 5> kDataClasses{{
	{TaskDataClass::Public, "public"},
	{TaskDataClass::Internal, "internal"},
	{TaskDataClass::Confidential, "confidential"},
	{TaskDataClass::CustomerData, "customer-data"},
	{TaskDataClass::PersonalData, "personal-data"},
}};
constexpr std::array<std::pair<RunnerKind, std::string_view>, 2> kRunnerKinds{{{RunnerKind::Personal, "personal"}, {RunnerKind::OrgDedicated, "org-dedicated"}}};
constexpr std::array<std::pair<TaskVerdict, std::string_view>, 4> kVerdicts{{
	{TaskVerdict::Proceed, "proceed"},
	{TaskVerdict::AlreadyDone, "already-done"},
	{TaskVerdict::NeedsHuman, "needs-human"},
	{TaskVerdict::Reject, "reject"},
}};
constexpr std::array<std::pair<TaskOutcome, std::string_view>, 3> kOutcomes{{{TaskOutcome::Done, "done"}, {TaskOutcome::Failed, "failed"}, {TaskOutcome::Declined, "declined"}}};
constexpr std::array<std::pair<AssignmentState, std::string_view>, 6> kStates{{
	{AssignmentState::Queued, "queued"},
	{AssignmentState::Leased, "leased"},
	{AssignmentState::Done, "done"},
	{AssignmentState::Failed, "failed"},
	{AssignmentState::NeedsHuman, "needs-human"},
	{AssignmentState::Rejected, "rejected"},
}};
constexpr std::array<std::pair<RunnerIneligibleReason, std::string_view>, 8> kIneligible{{
	{RunnerIneligibleReason::Disconnected, "disconnected"},
	{RunnerIneligibleReason::Full, "full"},
	{RunnerIneligibleReason::Provider, "provider"},
	{RunnerIneligibleReason::Project, "project"},
	{RunnerIneligibleReason::Contract, "contract"},
	{RunnerIneligibleReason::DataClass, "data-class"},
	{RunnerIneligibleReason::UntrustedNeedsDedicated, "untrusted-needs-dedicated"},
	{RunnerIneligibleReason::ApprovalRequired, "approval-required"},
}};
constexpr std::array<std::pair<ResultRejectReason, std::string_view>, 3> kRejects{{
	{ResultRejectReason::NotHolder, "not-holder"},
	{ResultRejectReason::Expired, "expired"},
	{ResultRejectReason::UnknownAssignment, "unknown-assignment"},
}};

constexpr std::array<std::pair<ApprovalScope, std::string_view>, 7> kApprovalScopes{{
	{ApprovalScope::Irreversible, "irreversible"},
	{ApprovalScope::Data, "data"},
	{ApprovalScope::Cost, "cost"},
	{ApprovalScope::Public, "public"},
	{ApprovalScope::Secret, "secret"},
	{ApprovalScope::Product, "product"},
	{ApprovalScope::Other, "other"},
}};

template <typename T>
bool contains(const std::vector<T>& values, const T& value) {
	return std::find(values.begin(), values.end(), value) != values.end();
}

bool holds_live_lease(const AssignmentRecord& record, std::string_view assignment_id, std::string_view runner_id, std::int64_t now) {
	return record.state == AssignmentState::Leased && record.assignment_id == assignment_id && record.runner_id == runner_id
		&& record.lease_expires_at && now < *record.lease_expires_at;
}

AssignmentRecord requeue_or_fail(AssignmentRecord record) {
	record.lease_expires_at.reset();
	record.state = record.attempts >= kTaskMaxAttempts ? AssignmentState::Failed : AssignmentState::Queued;
	return record;
}

AssignmentRecord apply_result(AssignmentRecord record, const ResultInput& result, std::string_view assignment_id, std::string_view runner_id) {
	record.lease_expires_at.reset();
	record.result_unknown = false;
	record.settled = SettledLease{std::string(assignment_id), std::string(runner_id)};
	if (result.verdict) {
		switch (*result.verdict) {
		case TaskVerdict::Proceed:	//精査を通った。作業の段として配り直す (段の切り替えは台帳が行う)
			record.state = AssignmentState::Queued;
			record.attempts = 0;
			return record;
		case TaskVerdict::AlreadyDone: record.state = AssignmentState::Done; return record;
		case TaskVerdict::NeedsHuman: record.state = AssignmentState::NeedsHuman; return record;
		case TaskVerdict::Reject: record.state = AssignmentState::Rejected; return record;
		}
	}
	switch (*result.outcome) {
	case TaskOutcome::Done: record.state = AssignmentState::Done; return record;
	case TaskOutcome::Failed: record.state = AssignmentState::Failed; return record;
	case TaskOutcome::Declined: return requeue_or_fail(std::move(record));	//別のランナーへ回す
	}
	return record;
}

} // namespace

std::string_view name_of(TaskContract value) { return name_from(kContracts, value); }
std::string_view name_of(TaskStage value) { return name_from(kStages, value); }
std::string_view name_of(TaskDataClass value) { return name_from(kDataClasses, value); }
std::string_view name_of(RunnerKind value) { return name_from(kRunnerKinds, value); }
std::string_view name_of(TaskVerdict value) { return name_from(kVerdicts, value); }
std::string_view name_of(TaskOutcome value) { return name_from(kOutcomes, value); }
std::string_view name_of(AssignmentState value) { return name_from(kStates, value); }
std::string_view name_of(RunnerIneligibleReason value) { return name_from(kIneligible, value); }
std::string_view name_of(ResultRejectReason value) { return name_from(kRejects, value); }
std::string_view name_of(ApprovalScope value) { return name_from(kApprovalScopes, value); }

std::optional<TaskContract> parse_contract(std::string_view text) { return parse_from(kContracts, text); }
std::optional<TaskStage> parse_stage(std::string_view text) { return parse_from(kStages, text); }
std::optional<TaskDataClass> parse_data_class(std::string_view text) { return parse_from(kDataClasses, text); }
std::optional<RunnerKind> parse_runner_kind(std::string_view text) { return parse_from(kRunnerKinds, text); }
std::optional<TaskVerdict> parse_verdict(std::string_view text) { return parse_from(kVerdicts, text); }
std::optional<TaskOutcome> parse_outcome(std::string_view text) { return parse_from(kOutcomes, text); }
std::optional<ApprovalScope> parse_approval_scope(std::string_view text) { return parse_from(kApprovalScopes, text); }

int data_class_rank(TaskDataClass value) { return static_cast<int>(value); }

TaskContract contract_for(RunnerKind kind) {
	return kind == RunnerKind::OrgDedicated ? TaskContract::OrgKey : TaskContract::Subscription;
}

std::optional<RunnerIneligibleReason> runner_ineligibility(const AssignableTask& task, const RunnerCapability& runner) {
	if (!runner.connected) return RunnerIneligibleReason::Disconnected;
	if (runner.active >= runner.capacity) return RunnerIneligibleReason::Full;
	if (!contains(runner.contracts, contract_for(runner.kind))) return RunnerIneligibleReason::Contract;
	if (!contains(runner.providers, task.provider)) return RunnerIneligibleReason::Provider;
	if (!contains(runner.projects, task.project)) return RunnerIneligibleReason::Project;
	if (data_class_rank(task.data_class) > data_class_rank(runner.data_class_max)) return RunnerIneligibleReason::DataClass;
	if (task.untrusted_input && runner.kind != RunnerKind::OrgDedicated) return RunnerIneligibleReason::UntrustedNeedsDedicated;
	if (task.data_class == TaskDataClass::PersonalData && !task.approved && runner.kind != RunnerKind::OrgDedicated) return RunnerIneligibleReason::ApprovalRequired;
	return std::nullopt;
}

std::optional<RunnerCapability> select_runner(const AssignableTask& task, const std::vector<RunnerCapability>& runners) {
	const RunnerCapability* best = nullptr;
	for (const auto& runner : runners) {
		if (runner_ineligibility(task, runner)) continue;
		if (!best || runner.active < best->active || (runner.active == best->active && runner.runner_id < best->runner_id)) best = &runner;
	}
	if (!best) return std::nullopt;
	return *best;
}

AssignmentRecord new_assignment_record(std::string task_id) {
	AssignmentRecord record;
	record.task_id = std::move(task_id);
	return record;
}

std::optional<AssignmentRecord> grant_lease(const AssignmentRecord& record, const LeaseInput& input) {
	if (record.state != AssignmentState::Queued) return std::nullopt;
	AssignmentRecord next = record;
	next.state = AssignmentState::Leased;
	next.assignment_id = input.assignment_id;
	next.runner_id = input.runner_id;
	next.lease_expires_at = input.now + input.lease_ms;
	next.attempts = record.attempts + 1;
	return next;
}

std::optional<AssignmentRecord> renew_lease(const AssignmentRecord& record, const LeaseInput& input) {
	if (!holds_live_lease(record, input.assignment_id, input.runner_id, input.now)) return std::nullopt;
	AssignmentRecord next = record;
	next.lease_expires_at = input.now + input.lease_ms;
	return next;
}

ResultDecision decide_result(const AssignmentRecord& record, std::string_view assignment_id, std::string_view runner_id,
	std::int64_t now, const ResultInput& result) {
	ResultDecision decision;
	if (record.settled && record.settled->assignment_id == assignment_id) {
		if (record.settled->runner_id == runner_id) {
			decision.accepted = true;
			decision.duplicate = true;
		} else {
			decision.reason = ResultRejectReason::NotHolder;
		}
		return decision;
	}
	if (record.assignment_id != assignment_id) {
		decision.reason = ResultRejectReason::UnknownAssignment;
		return decision;
	}
	if (record.runner_id != runner_id) {
		decision.reason = ResultRejectReason::NotHolder;
		return decision;
	}
	const bool late = result.outcome && *result.outcome != TaskOutcome::Declined && (record.state == AssignmentState::Leased || record.result_unknown);
	if (!holds_live_lease(record, assignment_id, runner_id, now) && !late) {
		decision.reason = ResultRejectReason::Expired;
		return decision;
	}
	decision.accepted = true;
	decision.next = apply_result(record, result, assignment_id, runner_id);
	return decision;
}

AssignmentRecord expire_lease(const AssignmentRecord& record, std::int64_t now) {
	if (record.state != AssignmentState::Leased || !record.lease_expires_at || now < *record.lease_expires_at) return record;
	AssignmentRecord next = record;
	next.lease_expires_at.reset();
	next.state = AssignmentState::NeedsHuman;
	next.result_unknown = true;
	return next;
}

AssignmentRecord return_undelivered(const AssignmentRecord& record) { return record.state == AssignmentState::Leased ? requeue_or_fail(record) : record; }

} // namespace concordia::federation
