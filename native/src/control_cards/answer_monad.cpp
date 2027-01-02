// Domain: control-cards
#include "control_cards/answer_monad.hpp"

#include "http/card_answer_way.hpp"
#include "http/routes.hpp"

#include <lapilli/json.hpp>

namespace concordia::control_cards::monad {

Answers guess_answers(const Board& board) {
	Answers out;
	for (const auto& card : board.cards) {
		if (http::card_answer_way(card, board.viewer).at("kind") == "none") continue;
		out.likely.push_back(Answer{card.id});
		if (out.likely.size() == kLikelyAnswers) break;
	}
	return out;
}

Rows write_rows(const Board& board) {
	Rows out;
	out.discarded_count = board.discarded_count;
	out.rows.reserve(board.cards.size());
	for (const auto& card : board.cards) {
		auto row = http::card_json(card);
		row["answer"] = http::card_answer_way(card, board.viewer);
		out.rows.push_back(Rows::Row{card.id, lapilli::json::stringify(row)});
	}
	return out;
}

Body join_rows(const Rows& rows, const Answer& answer) {
	std::size_t size = 64;
	for (const auto& row : rows.rows) size += row.text.size() + 1;
	Body out;
	out.text.reserve(size);
	out.text = "{\"cards\":[";
	bool first = true;
	for (const auto& row : rows.rows) {
		if (row.card_id == answer.card_id) continue;
		if (!first) out.text += ',';
		first = false;
		out.text += row.text;
	}
	out.text += "],\"discarded_count\":" + std::to_string(rows.discarded_count) + "}";
	return out;
}

} // namespace concordia::control_cards::monad
