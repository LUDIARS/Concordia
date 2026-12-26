// Domain: gen5-flow
#include "gen5/status.hpp"

#include "gen5/cycle.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace concordia::gen5 {

namespace {

constexpr std::int64_t kMinuteMs = 60'000;

//a が b より新しいか。observed_at → seq の順に比べる (seq が無い方は古いとみなす)
bool newer(const Signal& a, const Signal& b) {
	if (a.observed_at != b.observed_at) return a.observed_at > b.observed_at;
	return a.seq.value_or(-1) > b.seq.value_or(-1);
}

const Signal* last_signal_of(const StepDefinition& step, const std::vector<Signal>& signals) {
	const std::set<std::string> wanted(step.signals.begin(), step.signals.end());
	const Signal* last = nullptr;
	for (const auto& signal : signals) {
		if (!wanted.count(signal_key(signal.source, signal.kind))) continue;
		if (!last || newer(signal, *last)) last = &signal;
	}
	return last;
}

StepView base_view(const StepDefinition& step, const Signal* last, StepState state) {
	StepView view;
	view.id = step.id;
	view.name = step.name;
	view.owner = step.owner;
	view.signals = step.signals;
	if (last) view.last_event = *last;
	view.state = state;
	view.stalled_after_minutes = step.stalled_after_minutes;
	return view;
}

} // namespace

const char* step_state_name(StepState state) {
	switch (state) {
	case StepState::Idle: return "idle";
	case StepState::Active: return "active";
	case StepState::Stalled: return "stalled";
	case StepState::NoSignal: return "no_signal";
	case StepState::Unknown: return "unknown";
	}
	return "unknown";
}

StepsJudgment judge_steps(const std::vector<StepDefinition>& steps, const std::vector<Signal>& signals, std::int64_t now_ms) {
	std::vector<const Signal*> lasts;
	lasts.reserve(steps.size());
	for (const auto& step : steps) lasts.push_back(last_signal_of(step, signals));

	std::optional<StepId> current_id;
	const Signal* current_last = nullptr;
	for (std::size_t i = 0; i < steps.size(); ++i) {
		const Signal* last = lasts[i];
		if (!last) continue;
		//同じ新しさなら (同じ記録が 2 つのステップにあるときなど) 後のステップを current にする
		if (!current_last || newer(*last, *current_last) || (!newer(*current_last, *last) && steps[i].id > *current_id)) {
			current_id = steps[i].id;
			current_last = last;
		}
	}

	StepsJudgment out;
	out.current_step = current_id;
	for (std::size_t i = 0; i < steps.size(); ++i) {
		const Signal* last = lasts[i];
		StepState state;
		if (!last) state = StepState::NoSignal;
		else if (now_ms - last->observed_at < static_cast<std::int64_t>(steps[i].stalled_after_minutes) * kMinuteMs) state = StepState::Active;
		else state = current_id == steps[i].id ? StepState::Stalled : StepState::Idle;
		out.steps.push_back(base_view(steps[i], last, state));
	}
	return out;
}

StepsJudgment unknown_steps(const std::vector<StepDefinition>& steps) {
	StepsJudgment out;
	for (const auto& step : steps) out.steps.push_back(base_view(step, nullptr, StepState::Unknown));
	return out;
}

std::optional<CycleView> judge_cycle(const std::vector<Signal>& signals) {
	const Signal* last = nullptr;
	for (const auto& signal : signals) {
		if (signal.source != kCcSource || signal.kind != kCycleKind) continue;
		if (!last || newer(signal, *last)) last = &signal;
	}
	if (!last) return std::nullopt;
	const auto number = parse_cycle_summary(last->summary);
	if (!number) return std::nullopt;
	return CycleView{*number, last->observed_at};
}

std::vector<Signal> merge_return_signals(const std::optional<MergeReturnFact>& any, const std::optional<MergeReturnFact>& queued) {
	const std::string prefix = std::string(kMergeReturnSource) + ":";
	auto to_signal = [&](const MergeReturnFact& record, const std::string& signal) {
		Signal out;
		out.source = kMergeReturnSource;
		out.kind = signal.substr(prefix.size());
		out.summary = record.status + " " + record.merge_commit_sha.substr(0, 12) + " (" + record.branch + ")";
		if (record.reason && !record.reason->empty()) out.summary += ": " + *record.reason;
		out.observed_at = record.observed_at;
		out.received_at = record.observed_at;
		return out;
	};
	std::vector<Signal> signals;
	if (any) signals.push_back(to_signal(*any, kMergeObservedSignal));
	if (queued) signals.push_back(to_signal(*queued, kMergeQueuedSignal));
	return signals;
}

std::optional<std::string> resolve_gen5_project_code(std::string_view raw, const std::vector<ProjectCodeCandidate>& registered) {
	const std::string code = resolve_project_code(raw, registered);
	for (const auto& row : registered) {
		if (row.code == code) return code;
	}
	return std::nullopt;
}

std::vector<std::string> event_project_aliases(const std::string& code, const std::vector<std::string>& stored_codes,
	const std::vector<ProjectCodeCandidate>& registered) {
	std::vector<std::string> aliases{code};
	for (const auto& stored : stored_codes) {
		if (resolve_project_code(stored, registered) != code) continue;
		if (std::find(aliases.begin(), aliases.end(), stored) == aliases.end()) aliases.push_back(stored);
	}
	return aliases;
}

const char* service_state_name(ServiceState state) {
	switch (state) {
	case ServiceState::Running: return "running";
	case ServiceState::Stopped: return "stopped";
	case ServiceState::Crashed: return "crashed";
	case ServiceState::Unknown: return "unknown";
	case ServiceState::NotRegistered: return "not_registered";
	}
	return "unknown";
}

ServiceState gen5_service_state(std::string_view excubitor_state) {
	if (excubitor_state == "running") return ServiceState::Running;
	if (excubitor_state == "stopped") return ServiceState::Stopped;
	if (excubitor_state == "crashed") return ServiceState::Crashed;
	return ServiceState::Unknown;
}

std::vector<ServiceView> project_gen5_services(const std::vector<ServiceSteps>& table, const std::vector<ExcubitorService>& services) {
	//同じ code が 2 度あれば後の方 (TS の new Map と同じ)
	std::map<std::string, const ExcubitorService*> by_code;
	for (const auto& service : services) by_code[service.code] = &service;
	std::vector<ServiceView> out;
	for (const auto& row : table) {
		ServiceView view;
		view.code = row.code;
		view.gen5_steps = row.steps;
		const auto found = by_code.find(row.code);
		if (found != by_code.end()) {
			view.name = found->second->name;
			view.state = gen5_service_state(found->second->state);
		} else {
			view.state = ServiceState::NotRegistered;
		}
		out.push_back(std::move(view));
	}
	return out;
}

} // namespace concordia::gen5
