// Domain: control-cards
// 投機の例。人が判断カードに答えた後に出す「開いているカードの一覧」を、答えを待つ間に作っておく。
// ここの関数は、渡された値だけを見る。つなぐのは monad/harmony/card-answer.harmony.json、DB は answer_edges.hpp。本番の画面は今のまま。
#pragma once
#include "control_cards/card.hpp"
#include "control_cards/reminder_monad.hpp"
#include "hub/hub_board.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace concordia::control_cards::monad {

//見ている人の一覧の元。見えないカードは入れない
struct Board {
	std::vector<ControlCard> cards;
	hub::Viewer viewer;
	std::int64_t discarded_count = 0;
};
//どのカードに答えたか。答えの中身 (2 択・自由な文) で一覧は変わらず、カードが閉じる事だけが効く
struct Answer {
	std::string card_id;
	friend bool operator==(const Answer&, const Answer&) = default;
};
struct Answers {
	std::vector<Answer> likely;	//ありそうな順
};
//一覧の 1 行ずつ。答えに依らない
struct Rows {
	struct Row {
		std::string card_id, text;
	};
	std::vector<Row> rows;
	std::int64_t discarded_count = 0;
};
struct Body {
	std::string text;	//GET /v1/control/cards の本文と同じ
};

inline constexpr std::size_t kLikelyAnswers = 3;

// 一覧の MONAD
Answers guess_answers(const Board& board);	//上から順に捌く、と見る
Rows write_rows(const Board& board);
Body join_rows(const Rows& rows, const Answer& answer);

} // namespace concordia::control_cards::monad
