// Domain: federation
#include "federation/ledger_distributor.hpp"

namespace concordia::federation {

gen5::DistributedTaskStatus distributed_status_of(const TaskView& task) {
	using State = gen5::DistributedTaskStatus::State;
	gen5::DistributedTaskStatus out;
	const std::string verdict_reason = task.verdict ? task.verdict->reason : std::string();
	switch (task.state) {
	case AssignmentState::Queued:
	case AssignmentState::Leased:
		out.state = State::Pending;
		break;
	case AssignmentState::Done:
		out.state = State::Done;
		out.summary = task.result ? task.result->summary : verdict_reason;
		break;
	case AssignmentState::Failed:
		out.state = State::Failed;
		out.summary = task.result ? task.result->summary : verdict_reason;
		break;
	case AssignmentState::NeedsHuman:
	case AssignmentState::Rejected:
		out.state = State::Refused;
		out.summary = task.result_unknown && task.result ? task.result->summary : verdict_reason;
		break;
	}
	return out;
}

std::string LedgerTaskDistributor::submit(const gen5::DistributedTaskRequest& request) {
	SubmitTaskInput input;
	input.project = request.project;
	input.provider = request.provider;
	input.data_class = data_class_;
	input.untrusted_input = false;
	input.brief = request.brief;
	return ledger_.submit(input).task_id;
}

std::optional<gen5::DistributedTaskStatus> LedgerTaskDistributor::status(const std::string& task_id) const {
	const auto task = ledger_.get(task_id);
	if (!task) return std::nullopt;
	return distributed_status_of(*task);
}

} // namespace concordia::federation
