// Domain: gen5-flow
#include "gen5/stage_tracker.hpp"

#include "gen5/keys.hpp"

namespace concordia::gen5 {

StageResult StageTracker::observe(const StageObservation& observation) {
	const auto step = step_of_signal(observation.source, observation.kind);
	if (!step) return {};
	const std::string stage_key = gen5_event_key(kStageKind, observation.origin_key);
	//同じ元の出来事を既に処理した (再送・再起動後の再観測)
	if (ledger_.has_event(stage_key)) return {step, std::nullopt, std::nullopt};

	const auto stage_summary_text = ledger_.latest_summary(observation.project_code, kStageKind);
	const auto cycle_summary_text = ledger_.latest_summary(observation.project_code, kCycleKind);
	TransitionInput input;
	input.previous_step = stage_summary_text ? parse_stage_summary(*stage_summary_text) : std::nullopt;
	input.current_cycle = cycle_summary_text ? parse_cycle_summary(*cycle_summary_text) : std::nullopt;
	input.next_step = *step;
	const Transition transition = decide_transition(input);
	if (!transition.stage) return {step, std::nullopt, std::nullopt};

	//周回を先に積む: 段階の記録が「処理済み」の印なので、間で止まっても次の観測で周回を数え直せる
	if (transition.cycle) {
		EventInput cycle;
		cycle.event_key = gen5_event_key(kCycleKind, observation.origin_key);
		cycle.kind = kCycleKind;
		cycle.project_code = observation.project_code;
		cycle.summary = cycle_summary(*transition.cycle, transition.stage->from);
		writer_.record(cycle);
	}
	EventInput stage;
	stage.event_key = stage_key;
	stage.kind = kStageKind;
	stage.project_code = observation.project_code;
	stage.summary = stage_summary(transition.stage->from, transition.stage->to);
	writer_.record(stage);
	return {step, transition.stage, transition.cycle};
}

} // namespace concordia::gen5
