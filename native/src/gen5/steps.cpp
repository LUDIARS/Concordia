// Domain: gen5-flow
#include "gen5/steps.hpp"

#include <algorithm>

namespace concordia::gen5 {

namespace {

std::string cc(const char* kind) {
	return std::string(kCcSource) + ":" + kind;
}

} // namespace

const std::vector<StepDefinition>& steps() {
	static const std::vector<StepDefinition> table = {
		{1, "自動で遊ぶ", "Ingenium", {"ig:playtest-review", "vo:ai-playtest-review"}, 1440},
		{2, "感想", "Ingenium（Voluptas の一時代行）",
			{"ig:feedback-stacked", "vo:playtest-judgment", "cf:comment", "cf:reply", "cf:ai-summary", "cf:rating"}, 1440},
		{3, "議論", "Discutere", {"di:discussion-concluded", "di:improvement_proposal"}, 1440},
		{4, "改善の提案", "AI", {"di:improvement_proposal", cc(kProposalKind), cc(kTriageKind)}, 720},
		{5, "試作の流れ管理", "Conflux", {cc(kRelayedKind), "cf:tide-closed", "cf:build", "cf:playtest", "cf:adoption"}, 1440},
		{6, "スプリント自走", "Actio", {cc(kActioTaskKind), "terpsichore:sprint-decision"}, 2880},
		{7, "実装・審査・取り込み", "Cc セッション → Anatomia・Augur → Revisor",
			{cc(kImplementStartedKind), cc(kReviewStartedKind), cc(kReviewVerdictKind)}, 1440},
		{8, "再試遊", "Revisor マージ → Ingenium", {kMergeObservedSignal, kMergeQueuedSignal, cc(kReplayStartedKind)}, 1440},
	};
	return table;
}

const std::vector<std::string>& bookkeeping_signals() {
	static const std::vector<std::string> list = {cc(kStageKind), cc(kCycleKind)};
	return list;
}

const std::vector<ServiceSteps>& services() {
	static const std::vector<ServiceSteps> table = {
		{"ingenium", {1, 2, 8}}, {"discutere", {3}}, {"concordia", {4, 7, 8}}, {"conflux", {5}},
		{"actio", {6}}, {"anatomia", {7}}, {"augur", {7}}, {"revisor", {7}},
	};
	return table;
}

std::string signal_key(std::string_view source, std::string_view kind) {
	std::string key(source);
	key += ':';
	key += kind;
	return key;
}

std::optional<StepId> step_of_signal(std::string_view source, std::string_view kind) {
	const std::string key = signal_key(source, kind);
	const auto& book = bookkeeping_signals();
	if (std::find(book.begin(), book.end(), key) != book.end()) return std::nullopt;
	std::optional<StepId> found;
	for (const auto& step : steps()) {
		if (std::find(step.signals.begin(), step.signals.end(), key) != step.signals.end() && (!found || step.id > *found)) found = step.id;
	}
	return found;
}

} // namespace concordia::gen5
