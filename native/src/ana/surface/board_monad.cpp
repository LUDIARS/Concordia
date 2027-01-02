// Domain: ana-engine
#include "ana/surface/board_monad.hpp"

#include "ana/surface/cards.hpp"
#include "ana/surface/explain.hpp"
#include "ana/surface/rows.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string_view>

namespace concordia::ana::surface::monad {

namespace {

constexpr std::int64_t kCardsEveryMs = 60000;	//何も変わらなくても、自分のカードを見直す間隔 (runtime.cpp の kCardsEvery と同じ)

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

bool operator==(const Item& a, const Item& b) { return a.card && b.card ? same_item(*a.card, *b.card) : a.card.has_value() == b.card.has_value(); }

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
	if (waiting.answer) return {decision_card(*seen->decision, seen->run, *seen->work, *seen->flow, *state, seen->action.get(), site.web_base)};
	return {attention_card(seen->run, *seen->work, *state, waiting.late, site.web_base)};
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

std::string write_run_line(const Seen& seen, const Waiting& waiting) {
	return seen ? lapilli::json::stringify(run_row(seen->run, seen->work ? &*seen->work : nullptr, seen->flow.get(), waiting.late)) : std::string();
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

Question write_question(const Seen& seen, const Waiting& waiting) {
	if (!seen || !seen->decision || !waiting.answer) return {};
	const auto& decision = *seen->decision;
	auto line = lapilli::json::stringify(decision_row(decision, seen->run, seen->work ? &*seen->work : nullptr, seen->flow.get(), seen->action.get()));
	line.pop_back();
	return {std::move(line), decision.role, decision.project};
}

std::string join_questions(const std::vector<Question>& lines, const Rows& order, const Asker& asker, const MayAnswer& may) {
	std::string out = "{\"decisions\":[";
	add_lines(out, lines, order, &Question::text, [&](Row row) { return asker.verified && may.row[row] != 0 ? ",\"canAnswer\":true}" : ",\"canAnswer\":false}"; });
	return out + (asker.verified ? "],\"viewer\":{\"verified\":true}}" : "],\"viewer\":{\"verified\":false}}");
}

} // namespace concordia::ana::surface::monad
