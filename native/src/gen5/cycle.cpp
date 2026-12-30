// Domain: gen5-flow
// @spec Gen5 ループの送り手 (段階・周回・振り分け・中継・再試遊) / 段階の切り替わりと周回 (CC-GEN5-DRIVE-02)
#include "gen5/cycle.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>


namespace concordia::gen5 {

namespace {

constexpr StepId kCycleRestartFrom = 7;
constexpr const char* kNone = "なし";
constexpr std::string_view kArrow = "→";
constexpr std::string_view kCyclePrefix = "周回 ";

} // namespace

Transition decide_transition(const TransitionInput& input) {
	if (input.previous_step == input.next_step) return {};
	Transition out;
	out.stage = StageChange{input.previous_step, input.next_step};
	const bool restarts = input.next_step == 1
		&& (!input.current_cycle || (input.previous_step && *input.previous_step >= kCycleRestartFrom));
	if (restarts) out.cycle = input.current_cycle.value_or(0) + 1;
	return out;
}

std::string stage_summary(std::optional<StepId> from, StepId to) {
	return (from ? std::to_string(*from) : std::string(kNone)) + std::string(kArrow) + std::to_string(to);
}

std::optional<StepId> parse_stage_summary(std::string_view summary) {
	//TS: /→([1-8])$/ を trim 後に
	const std::string trimmed = lapilli::text::js_trim(summary);
	if (trimmed.size() < kArrow.size() + 1) return std::nullopt;
	const char last = trimmed.back();
	if (last < '1' || last > '8') return std::nullopt;
	if (trimmed.compare(trimmed.size() - 1 - kArrow.size(), kArrow.size(), kArrow) != 0) return std::nullopt;
	return static_cast<StepId>(last - '0');
}

std::string cycle_summary(int number, std::optional<StepId> from) {
	return std::string(kCyclePrefix) + std::to_string(number) + " を開始 (" + stage_summary(from, 1) + ")";
}

std::optional<int> parse_cycle_summary(std::string_view summary) {
	//TS: /^周回 (\d+) / で読み、安全な正の整数だけ
	if (summary.substr(0, kCyclePrefix.size()) != kCyclePrefix) return std::nullopt;
	std::size_t i = kCyclePrefix.size();
	const std::size_t digits_from = i;
	while (i < summary.size() && summary[i] >= '0' && summary[i] <= '9') ++i;
	if (i == digits_from || i >= summary.size() || summary[i] != ' ') return std::nullopt;
	const std::string_view digits = summary.substr(digits_from, i - digits_from);
	//int に収まらない桁は読めないものとする (TS は 2^53 まで。周回がそこまで行くことはない)
	if (digits.size() > 9) return std::nullopt;
	const int number = shared::require_integer<int>(digits);
	if (number <= 0) return std::nullopt;
	return number;
}

} // namespace concordia::gen5
