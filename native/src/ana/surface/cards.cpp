// Domain: ana-engine
#include "ana/surface/cards.hpp"

#include "ana/ledger/ledger.hpp"
#include "ana/surface/explain.hpp"
#include "ana/surface/rows.hpp"

namespace concordia::ana::surface {

using control_cards::CardSourceItem;

std::vector<CardSourceItem> card_items(LedgerTx& tx, const CardInput& input) {
	std::vector<CardSourceItem> out;
	std::map<std::string, FlowDefinition> flows;	//ダイジェスト → 定義
	for (const auto& run : ledger::open_runs(tx)) {
		const auto work = ledger::work(tx, run.work);
		auto flow = flows.find(run.flow_digest);
		if (flow == flows.end()) {
			const auto raw = ledger::flow_json(tx, run.flow_digest);
			auto parsed = raw ? parse_flow(*raw) : std::unexpected(ContractError{});
			if (!parsed) continue;
			flow = flows.emplace(run.flow_digest, std::move(*parsed)).first;
		}
		const FlowState* state = flow->second.state(run.state);
		if (!work || state == nullptr) continue;

		const auto decision = ledger::decision(tx, run.step.decision);
		if (run.status == RunStatus::waiting_person && decision && decision->status == DecisionStatus::open) {
			const auto action = decision->pin ? input.action(*decision->pin) : nullptr;
			out.push_back(decision_card(*decision, run, *work, flow->second, *state, action.get(), input.web_base));
			continue;
		}
		const bool late = stalled(run, *state, input.now);
		if (needs_attention(run, late)) out.push_back(attention_card(run, *work, *state, late, input.web_base));
	}
	return out;
}

} // namespace concordia::ana::surface
