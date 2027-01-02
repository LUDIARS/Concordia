// Domain: ana-engine
#include "ana/surface/board_monad.hpp"

#include "ana/engine/engine.hpp"
#include "ana/surface/cards.hpp"
#include "ana/surface/explain.hpp"
#include "shared/text.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string_view>

namespace concordia::ana::surface::monad {

using control_cards::CardKind;
using control_cards::CardSourceItem;

namespace {

constexpr std::size_t kActionLetters = 800;	//cards.cpp と同じ
constexpr std::int64_t kCardsEveryMs = 60000;	//何も変わらなくても、自分のカードを見直す間隔 (runtime.cpp の kCardsEvery と同じ)

void put(Json& out, const char* key, const std::string& value) {
	if (!value.empty()) out[key] = value;
}

std::string shown(const Json& value) { return value.is_string() ? value.get<std::string>() : value.dump(); }

Json request_rows(const Json& args) {
	Json out = Json::array();
	for (const auto& [name, value] : args.items()) {
		if (!value.is_object()) out.push_back({{"name", name}, {"value", shown(value)}});
		else for (const auto& [part, inner] : value.items()) out.push_back({{"name", name + "." + part}, {"value", shown(inner)}});
	}
	return out;
}

//order の順に、本文の中の 1 行ずつを足す。見る側が先に進んでいて、まだ行が無い時は飛ばす
void add_lines(std::string& out, const auto& lines, const Rows& order, const auto& text, const auto& tail) {
	std::size_t letters = out.size() + 64;
	for (const auto row : order) letters += row < lines.size() ? std::invoke(text, lines[row]).size() + 24 : 0;
	out.reserve(letters);
	for (const auto row : order) {
		if (row >= lines.size() || std::invoke(text, lines[row]).empty()) continue;
		if (out.back() != '[') out += ',';
		out.append(std::invoke(text, lines[row])).append(tail(row));
	}
}

} // namespace

bool operator==(const Item& a, const Item& b) {	//runtime.cpp の same_item と同じ
	if (!a.card || !b.card) return !a.card && !b.card;
	return a.card->source_kind == b.card->source_kind && a.card->source_key == b.card->source_key && a.card->summary == b.card->summary && a.card->human_action == b.card->human_action;
}

Waiting judge(const Seen& seen, const Time& time) {
	Waiting out;
	if (!seen) return out;
	const auto& run = seen->run;
	const auto* state = seen->state();
	if (state != nullptr && (run.status == RunStatus::running || run.status == RunStatus::cancelling)) {
		out.late = stalled(run, *state, time.now_ms);
		(out.late ? out.from : out.until) = run.step.entered_at + state->stalled_after_ms + 1;
	}
	out.needs_person = needs_attention(run, out.late);
	out.answer = run.status == RunStatus::waiting_person && seen->decision.has_value();
	return out;
}

Item write_item(const Seen& seen, const Waiting& waiting, const Site& site) {
	//1 つ前の値を見る回りでは、待ちが実行より 1 回古い。判断がもう無い事があり、待ちが追いつく次の回に直る
	if (!seen || (waiting.answer ? !seen->decision : !waiting.needs_person)) return {};
	const auto* state = seen->state();
	if (!seen->work || state == nullptr) return {};
	const auto& run = seen->run;
	CardSourceItem item;
	item.project = run.project;
	std::string summary, action;
	if (waiting.answer) {
		const auto& decision = *seen->decision;
		const auto then = consequences(*seen->flow, *state, seen->action.get());
		item.source_kind = kDecisionCards;
		item.source_key = decision.id;
		summary = "「" + seen->work->title + "」の判断: " + decision.command;
		action = "止まっている理由: " + decision.reason + "。対象: " + target_text(*seen->work, decision) + "。期限: " + clock_text(decision.expires_at) + " (日本時間)。" + then.allow +
			then.deny + "答えるのは画面からだけです。";
		item.raised_at = decision.created_at;
		item.link = site.web_base + "/ana#decision=" + decision.id;
	} else {
		const bool late = waiting.late;
		const auto reason = late ? Reason{"予定の時間を過ぎても進んでいません", "画面で経過を確かめ、必要なら取り消してください"} : reason_of(run);
		item.source_kind = kAttentionCards;
		item.source_key = run.id;
		item.card_kind = CardKind::human_action;
		summary = "「" + seen->work->title + "」: " + reason.why;
		action = "止まっている所: 「" + place_text(run, *state) + "」。" + reason.next + "。";
		item.raised_at = late ? run.step.entered_at + state->stalled_after_ms : run.updated_at;
		item.link = site.web_base + "/ana#run=" + run.id;
	}
	item.summary = shared::clip_text(summary, control_cards::kSummaryMaxChars);
	item.human_action = shared::clip_text(action, kActionLetters);
	return Item{std::move(item)};
}

std::optional<Settled> due(const harmony::Mark& mark, const Settled& last, const Time& time) {
	if (mark == last.mark && time.now_ms - last.at < kCardsEveryMs) return std::nullopt;
	return Settled{mark, time.now_ms};
}

Deeds settle(const std::vector<Item>& wanted, const Rows& order, const KeptCards& kept, const Time& time) {
	Deeds out;
	out.at = time.now_ms;
	std::map<std::pair<std::string_view, std::string_view>, const Kept*> mine;
	for (const auto& card : kept.cards) mine.emplace(std::pair(std::string_view(card.source_kind), std::string_view(card.source_key)), &card);
	for (const std::string_view kind : {kDecisionCards, kAttentionCards}) {
		for (const auto row : order) {
			if (row >= wanted.size() || !wanted[row].card || wanted[row].card->source_kind != kind) continue;
			const auto& item = *wanted[row].card;
			const auto at = mine.find({item.source_kind, item.source_key});
			if (at == mine.end()) {
				out.open.push_back(item);
				continue;
			}
			const auto& card = *at->second;
			if (card.open && (card.summary != item.summary || card.link != item.link || card.human_action != item.human_action || card.card_kind != item.card_kind || card.owner_user_id != item.owner_user_id)) {
				out.refresh.push_back({card.id, item});
			}
			mine.erase(at);
		}
	}
	for (const auto& card : kept.cards) {
		if (card.open && mine.contains({card.source_kind, card.source_key})) out.close.push_back(card.id);
	}
	return out;
}

std::string write_run_line(const Seen& seen, const Waiting& waiting) {	//views.cpp の summary_of と同じ 1 行
	if (!seen) return {};
	const auto& run = seen->run;
	const auto* state = seen->state();
	Json out = {{"id", run.id}, {"work", run.work}, {"title", seen->work ? seen->work->title : ""}, {"project", run.project}, {"flow", run.flow}, {"flowSummary", seen->flow ? seen->flow->summary : ""},
		{"status", std::string(name_of(run.status))}, {"statusText", std::string(status_text(run.status))}, {"state", run.state},
		{"stateText", state != nullptr ? place_text(run, *state) : ""}, {"stalled", waiting.late}, {"unsure", run.step.lost_at.has_value()}, {"needsPerson", waiting.needs_person},
		{"createdAt", format_time(run.created_at)}, {"updatedAt", format_time(run.updated_at)}};
	if (run.finished_at) out["finishedAt"] = format_time(*run.finished_at);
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
	return lapilli::json::stringify(out);
}

Rows newest_first(const Rows& order, const std::vector<Seen>& seen) {
	auto out = order;
	std::ranges::sort(out, std::ranges::greater{}, [&](Row row) { return seen[row]->run.updated_at; });
	return out;
}

std::string join_runs(const std::vector<std::string>& text, const Rows& open, const Rows& ended) {
	std::string out = "{\"runs\":[";
	auto order = open;
	order.insert(order.end(), ended.begin(), ended.end());
	add_lines(out, text, order, std::identity{}, [](Row) { return ""; });
	return out + "]}";
}

Question write_question(const Seen& seen, const Waiting& waiting) {	//views.cpp の decision_json と同じ 1 行
	if (!seen || !seen->decision || !waiting.answer) return {};
	const auto& decision = *seen->decision;
	const auto& run = seen->run;
	Json out = {{"id", decision.id}, {"rev", decision.rev}, {"run", decision.run}, {"project", decision.project}, {"title", seen->work ? seen->work->title : ""},
		{"command", decision.command}, {"reason", decision.reason}, {"role", decision.role}, {"status", std::string(name_of(decision.status))}, {"attempt", decision.attempt},
		{"createdAt", format_time(decision.created_at)}, {"expiresAt", format_time(decision.expires_at)}};
	if (seen->work) out["target"] = target_text(*seen->work, decision);
	if (decision.choice) out["choice"] = std::string(name_of(*decision.choice));
	put(out, "settledBy", decision.settled_by);
	if (decision.settled_at) out["settledAt"] = format_time(*decision.settled_at);
	put(out, "taskRevision", decision.task_revision);
	put(out, "inputHash", decision.input_hash);
	put(out, "idem", decision.idem);
	if (decision.pin) out["pin"] = to_json(*decision.pin);
	if (const auto* state = seen->state()) {
		const auto then = consequences(*seen->flow, *state, seen->action.get());
		out["then"] = {{"allow", then.allow}, {"deny", then.deny}, {"expire", then.expire}, {"writes", then.writes}};
		Json asked = state->ask ? run.step.args : run.inputs;
		if (state->ask) {
			for (const auto& [name, binding] : state->with) {
				if (binding.source == Binding::Source::written) asked[name] = seen->flow->texts.at(binding.name);
			}
		}
		out["request"] = request_rows(asked);
	}
	auto line = lapilli::json::stringify(out);
	line.pop_back();
	return {std::move(line), decision.role, decision.project};
}

std::string join_questions(const std::vector<Question>& lines, const Rows& order, const Asker& asker, const MayAnswer& may) {
	std::string out = "{\"decisions\":[";
	add_lines(out, lines, order, &Question::text, [&](Row row) { return asker.verified && may.row[row] != 0 ? ",\"canAnswer\":true}" : ",\"canAnswer\":false}"; });
	return out + (asker.verified ? "],\"viewer\":{\"verified\":true}}" : "],\"viewer\":{\"verified\":false}}");
}

} // namespace concordia::ana::surface::monad
