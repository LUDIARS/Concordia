// Domain: control-cards
#include "control_cards/answer_edges.hpp"

namespace concordia::control_cards::monad {

using lapilli::sqlite::Statement;

AnswerEdges::AnswerEdges(lapilli::sqlite::Database db, lapilli::sqlite::Database cards, hub::Viewer viewer)
	: db_(std::move(db)), cards_(std::move(cards)), viewer_(std::move(viewer)) {}

Version AnswerEdges::version() {
	auto statement = db_.prepare("PRAGMA data_version");
	return Version{statement.first([](const Statement& row) { return row.column_int64(0); }).value_or(0), written_};
}

Board AnswerEdges::read() {
	Board out;
	out.viewer = viewer_;
	for (auto& card : cards_.list(CardState::open, 0)) {
		if (hub::can_see(viewer_, card.owner_user_id)) out.cards.push_back(std::move(card));
	}
	out.discarded_count = cards_.count_discarded();
	return out;
}

void AnswerEdges::wait(Followed& ahead) {
	const auto seen_at = version();	//読むより先に印を取る。読む間に変わった分は、答えの時に印の違いで分かる
	auto board = read();
	auto answers = guess_answers(board);
	ahead.start(seen_at, std::move(board), std::move(answers.likely));
}

Body AnswerEdges::answer(Followed& ahead, const Answer& answer, std::int64_t now_ms) {
	std::optional<Body> ready;
	{
		lapilli::sqlite::Transaction group(db_);	//書き手の鍵を取ってから印を見るので、見た後に割り込まれない
		ready = ahead.take(version(), answer);
		auto statement = db_.prepare("UPDATE control_cards SET state = 'closed', closed_at = ?, close_reason = 'answered', updated_at = ? WHERE id = ? AND state = 'open'");
		statement.bind_all(now_ms, now_ms, answer.card_id);
		statement.run();
		group.commit();
		++written_;
	}
	return ready ? std::move(*ready) : follow(read(), answer);
}

} // namespace concordia::control_cards::monad
