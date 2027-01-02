// Domain: ana-engine
#include "ana/surface/rows.hpp"

#include "ana/engine/engine.hpp"
#include "ana/surface/cards.hpp"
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

void put(Json& out, const char* key, const std::string& value) {
	if (!value.empty()) out[key] = value;
}

void put_time(Json& out, const char* key, const std::optional<std::int64_t>& value) {
	if (value) out[key] = format_time(*value);
}

Json request_rows(const Json& args) {
	Json out = Json::array();
	for (const auto& [name, value] : args.items()) {
		if (value.is_object()) {
			for (const auto& [part, inner] : value.items()) out.push_back({{"name", name + "." + part}, {"value", inner.is_string() ? inner.get<std::string>() : inner.dump()}});
		} else {
			out.push_back({{"name", name}, {"value", value.is_string() ? value.get<std::string>() : value.dump()}});
		}
	}
	return out;
}

Json run_row(const Run& run, const Work* work, const FlowDefinition* flow, bool late) {
	const auto* state = flow != nullptr ? flow->state(run.state) : nullptr;
	Json out = {{"id", run.id}, {"work", run.work}, {"title", work != nullptr ? work->title : ""}, {"project", run.project}, {"flow", run.flow}, {"flowSummary", flow != nullptr ? Json(flow->summary) : Json("")},
		{"status", std::string(name_of(run.status))}, {"statusText", std::string(status_text(run.status))}, {"state", run.state},
		{"stateText", state != nullptr ? place_text(run, *state) : ""}, {"stalled", late}, {"unsure", run.step.lost_at.has_value()}, {"needsPerson", needs_attention(run, late)},
		{"createdAt", format_time(run.created_at)}, {"updatedAt", format_time(run.updated_at)}};
	put_time(out, "finishedAt", run.finished_at);
	//ループの画面 (spec/feature/workflow-loops.md) が、何周めかと、いつからこの段かを出すのに使う
	const auto visits = run.visits.find(run.state);
	out["visits"] = visits == run.visits.end() ? 0 : visits->second;
	if (!is_terminal(run.status)) {
		out["enteredAt"] = format_time(run.step.entered_at);
		const auto reason = reason_of(run);
		put(out, "why", reason.why);
		put(out, "next", reason.next);
	}
	put(out, "reason", run.reason);
	put(out, "message", run.message);
	return out;
}

Json decision_row(const Decision& decision, const Run& run, const Work* work, const FlowDefinition* flow, const Action* action) {
	Json out = {{"id", decision.id}, {"rev", decision.rev}, {"run", decision.run}, {"project", decision.project}, {"title", work != nullptr ? work->title : ""},
		{"command", decision.command}, {"reason", decision.reason}, {"role", decision.role}, {"status", std::string(name_of(decision.status))}, {"attempt", decision.attempt},
		{"createdAt", format_time(decision.created_at)}, {"expiresAt", format_time(decision.expires_at)}};
	if (work != nullptr) out["target"] = target_text(*work, decision);
	if (decision.choice) out["choice"] = std::string(name_of(*decision.choice));
	put(out, "settledBy", decision.settled_by);
	put_time(out, "settledAt", decision.settled_at);
	put(out, "taskRevision", decision.task_revision);
	put(out, "inputHash", decision.input_hash);
	put(out, "idem", decision.idem);
	if (decision.pin) out["pin"] = to_json(*decision.pin);
	const auto* state = decision.status == DecisionStatus::open && flow != nullptr ? flow->state(run.state) : nullptr;
	if (state == nullptr) return out;
	const auto then = consequences(*flow, *state, action);
	out["then"] = {{"allow", then.allow}, {"deny", then.deny}, {"expire", then.expire}, {"writes", then.writes}};
	//サービスに頼まない工程では、始めたときの入力が判断の対象になる
	Json asked = state->ask ? run.step.args : run.inputs;
	if (state->ask) {
		//頼む文は、ハッシュではなく文を見せる
		for (const auto& [name, binding] : state->with) {
			if (binding.source == Binding::Source::written) asked[name] = flow->texts.at(binding.name);
		}
	}
	out["request"] = request_rows(asked);
	return out;
}

CardSourceItem decision_card(const Decision& decision, const Run& run, const Work& work, const FlowDefinition& flow, const FlowState& state, const Action* action, const std::string& web_base) {
	const auto then = consequences(flow, state, action);
	auto item = base_item(kDecisionCards, decision.id, run, "「" + work.title + "」の判断: " + decision.command,
		"止まっている理由: " + decision.reason + "。対象: " + target_text(work, decision) + "。期限: " + clock_text(decision.expires_at) + " (日本時間)。" +
			then.allow + then.deny + "答えるのは画面からだけです。");
	item.raised_at = decision.created_at;
	item.link = web_base + "/ana#decision=" + decision.id;
	return item;
}

CardSourceItem attention_card(const Run& run, const Work& work, const FlowState& state, bool late, const std::string& web_base) {
	const auto reason = late ? Reason{"予定の時間を過ぎても進んでいません", "画面で経過を確かめ、必要なら取り消してください"} : reason_of(run);
	auto item = base_item(kAttentionCards, run.id, run, "「" + work.title + "」: " + reason.why, "止まっている所: 「" + place_text(run, state) + "」。" + reason.next + "。");
	item.card_kind = CardKind::human_action;
	item.raised_at = late ? run.step.entered_at + state.stalled_after_ms : run.updated_at;
	item.link = web_base + "/ana#run=" + run.id;
	return item;
}

bool same_item(const CardSourceItem& a, const CardSourceItem& b) {
	return a.source_kind == b.source_kind && a.source_key == b.source_key && a.summary == b.summary && a.human_action == b.human_action;
}

} // namespace concordia::ana::surface
