// Domain: gen5-flow
// 段階の切り替わりと周回の判定 (純関数、spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-02)。
// TS 版 src/gen5-flow/domain/cycle.ts の写し。summary の書式と読み方をここで 1 か所に持つ。
#pragma once
#include "gen5/steps.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace concordia::gen5 {

struct TransitionInput {
	std::optional<StepId> previous_step;
	std::optional<int> current_cycle;
	StepId next_step = 1;
};

struct StageChange {
	std::optional<StepId> from;
	StepId to = 1;
	bool operator==(const StageChange&) const = default;
};

struct Transition {
	std::optional<StageChange> stage;
	std::optional<int> cycle;
};

//前と違うステップなら段階の記録を積む。次が 1 で、周回が無い (初回) か前が 7 以上なら周回 +1 (初回は 1)
Transition decide_transition(const TransitionInput& input);

//段階の記録の summary: "<前>→<後>" (前が無ければ "なし")
std::string stage_summary(std::optional<StepId> from, StepId to);
std::optional<StepId> parse_stage_summary(std::string_view summary);
//周回の記録の summary: "周回 <n> を開始 (<前>→1)"
std::string cycle_summary(int number, std::optional<StepId> from);
std::optional<int> parse_cycle_summary(std::string_view summary);

} // namespace concordia::gen5
