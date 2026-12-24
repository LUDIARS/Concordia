// Domain: auto-loop
// @spec オートループモード
#include "auto_loop/runners.hpp"

#include <algorithm>
#include <array>

namespace concordia::auto_loop {

namespace {

constexpr std::array<const char*, 2> kProviders = {"claude", "codex"};
constexpr const char* kAlreadyDone = "already-done";

bool is_on(const federation::RunnerView& runner) { return runner.connected && runner.capacity > 0; }

} // namespace

std::optional<std::string> taker(const std::vector<federation::RunnerView>& runners, const std::string& project, const std::vector<std::string>& declined_by, const std::optional<std::string>& provider) {
	const auto takes = [&](const std::string& name) {
		federation::AssignableTask task;
		task.project = project;
		task.provider = name;
		return std::any_of(runners.begin(), runners.end(), [&](const auto& runner) {
			if (!is_on(runner) || std::find(declined_by.begin(), declined_by.end(), runner.runner_id) != declined_by.end()) return false;
			//空きは見ない
			const federation::RunnerCapability capability{runner.runner_id, runner.kind, true, 0, 1, runner.providers, runner.projects, runner.contracts, runner.data_class_max};
			return !federation::runner_ineligibility(task, capability);
		});
	};
	if (provider) return takes(*provider) ? provider : std::nullopt;
	for (const auto* name : kProviders) {
		if (takes(name)) return std::string(name);
	}
	return std::nullopt;
}

bool any_taker(const std::vector<federation::RunnerView>& runners) { return std::any_of(runners.begin(), runners.end(), is_on); }

RunState run_state(const federation::TaskView& task, const std::vector<federation::RunnerView>& runners) {
	using State = federation::AssignmentState;
	using Kind = RunState::Kind;
	RunState out;
	const auto reason = task.verdict ? task.verdict->reason : std::string();
	switch (task.state) {
	case State::Queued:
		out.has_taker = taker(runners, task.project, task.declined_by, task.provider).has_value();
		out.declined = !task.declined_by.empty();
		return out;
	case State::Leased: out.kind = Kind::Leased; return out;
	case State::Done:
		if (!task.result && task.verdict && task.verdict->verdict == kAlreadyDone) return {Kind::AlreadyDone, reason, true, false};
		out.kind = Kind::Completed;
		if (task.result) out.detail = task.result->result_url ? *task.result->result_url + "\n" + task.result->summary : task.result->summary;
		return out;
	case State::Failed: return {Kind::Failed, task.result ? task.result->summary : "受け手へ渡せないまま、やり直しの回数を超えました。", true, false};
	case State::Rejected: return {Kind::Failed, "精査で断られました: " + reason, true, false};
	case State::NeedsHuman:
		if (task.result_unknown && task.result) return {Kind::Unknown, task.result->summary, true, false};
		return {Kind::NeedsHuman, reason, true, false};
	}
	return out;
}

} // namespace concordia::auto_loop
