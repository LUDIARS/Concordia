// Domain: ana-engine
#include "ana/surface/cards.hpp"

#include "ana/ledger/ledger.hpp"
#include "ana/surface/explain.hpp"
#include "shared/text.hpp"

namespace concordia::ana::surface {

using control_cards::CardKind;
using control_cards::CardSourceItem;

namespace {

constexpr std::size_t kActionLetters = 800;

CardSourceItem base_item(const char* kind, const std::string& key, const Run& run, const std::string& summary, const std::string& action) {
	CardSourceItem item;
	item.source_kind = kind;
	item.source_key = key;
	item.summary = shared::clip_text(summary, control_cards::kSummaryMaxChars);
	item.human_action = shared::clip_text(action, kActionLetters);
	item.project = run.project;
	return item;
}

} // namespace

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
			const auto then = consequences(flow->second, *state, action.get());
			auto item = base_item(kDecisionCards, decision->id, run, "「" + work->title + "」の判断: " + decision->command,
				"止まっている理由: " + decision->reason + "。対象: " + target_text(*work, *decision) + "。期限: " + clock_text(decision->expires_at) + " (日本時間)。" +
					then.allow + then.deny + "答えるのは画面からだけです。");
			item.raised_at = decision->created_at;
			item.link = input.web_base + "/ana#decision=" + decision->id;
			out.push_back(std::move(item));
			continue;
		}
		const bool late = stalled(run, *state, input.now);
		if (!needs_attention(run, late)) continue;
		const auto reason = late ? Reason{"予定の時間を過ぎても進んでいません", "画面で経過を確かめ、必要なら取り消してください"} : reason_of(run);
		auto item = base_item(kAttentionCards, run.id, run, "「" + work->title + "」: " + reason.why, "止まっている所: 「" + place_text(run, *state) + "」。" + reason.next + "。");
		item.card_kind = CardKind::human_action;
		item.raised_at = late ? run.step.entered_at + state->stalled_after_ms : run.updated_at;
		item.link = input.web_base + "/ana#run=" + run.id;
		out.push_back(std::move(item));
	}
	return out;
}

} // namespace concordia::ana::surface
