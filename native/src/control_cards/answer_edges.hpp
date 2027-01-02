// Domain: control-cards
// 投機の例の端。カードを読み、答えの来たカードを閉じる。
#pragma once
#include "card-answer.harmony.hpp"
#include "control_cards/repository.hpp"

#include <lapilli/sqlite.hpp>

namespace concordia::control_cards::monad {

//Thread-safety: 1 本の糸から使う。渡す 2 本の接続は、この端だけの物
class AnswerEdges {
public:
	AnswerEdges(lapilli::sqlite::Database db, lapilli::sqlite::Database cards, hub::Viewer viewer);

	Board read();
	//待ち始め。読んだ一覧から、ありそうな答えの先を計算し始める
	void wait(Followed& ahead);
	//カードを閉じ、次の一覧を返す。先に出来ていて、その間にだれも表を変えていなければ、それを渡す
	Body answer(Followed& ahead, const Answer& answer, std::int64_t now_ms);

private:
	Version version();

	lapilli::sqlite::Database db_;
	ControlCardRepository cards_;
	hub::Viewer viewer_;
	std::int64_t written_ = 0;
};

} // namespace concordia::control_cards::monad
