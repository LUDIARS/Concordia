// Domain: ana-engine
// ワークフローの画面 (実行と判断の一覧) と判断カードを、窓の無い行動 (MONAD) に分けた試作。本番は cards.cpp と views.cpp のまま。
// ここの関数は、渡された値だけを見て、自分の値を 1 つ返す。DB、時計、記録を呼ばない (CTest の concordia.monad.board_windowless)。
// 値の入れ物、変わった行を見付ける所、つなぐ順は、宣言 monad/harmony/workflow-board.harmony.json から作る。端は board_edges.hpp。
#pragma once
#include "ana/ledger/records.hpp"
#include "control_cards/card.hpp"
#include "harmony/columns.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana::surface::monad {

using harmony::Row;
using Rows = std::vector<Row>;

struct Time {
	std::int64_t now_ms = 0;
};

//実行 1 件の、見えている値
struct RunSeen {
	Run run;
	std::optional<Work> work;
	std::optional<Decision> decision;	//今の工程の、開いている判断
	std::shared_ptr<const FlowDefinition> flow;	//固定した定義。引けなければ空
	std::shared_ptr<const Action> action;	//判断が頼む機能。引けなければ空

	[[nodiscard]] const FlowState* state() const { return flow ? flow->state(run.state) : nullptr; }
};
using Seen = std::optional<RunSeen>;	//空なら、空いた行

//人を待っているか。遅れは時刻だけでも変わるので、この値の正しい間 (from 以上 until 未満) を一緒に持つ
struct Waiting {
	bool late = false, needs_person = false, answer = false;
	std::int64_t from = std::numeric_limits<std::int64_t>::min(), until = std::numeric_limits<std::int64_t>::max();
	friend bool operator==(const Waiting&, const Waiting&) = default;
};

//この実行のために出したいカード。1 つの実行に多くて 1 枚
struct Item {
	std::optional<control_cards::CardSourceItem> card;
	friend bool operator==(const Item& a, const Item& b);	//人に見える所が同じか
};
//出し終えた所
struct Settled {
	harmony::Mark mark = 0;
	std::int64_t at = 0;
};
//今あるカードの、自分が書く列だけ
struct Kept {
	std::string id, source_kind, source_key, summary;
	bool open = false;	//違えば人が捨てた物
	std::optional<std::string> link, human_action, owner_user_id;
	control_cards::CardKind card_kind = control_cards::CardKind::human_judgment;
};
struct KeptCards {
	std::vector<Kept> cards;
};
struct Deeds {
	struct Refresh {
		std::string id;
		control_cards::CardSourceItem item;
	};
	std::vector<control_cards::CardSourceItem> open;
	std::vector<Refresh> refresh;
	std::vector<std::string> close;
	std::int64_t at = 0;	//決めた時刻
};

//答えを待つ判断の 1 行
struct Question {
	std::string text, role, project;	//text が空なら、もう待っていない。最後の canAnswer は見る人で変わるので、閉じずに置く
	friend bool operator==(const Question&, const Question&) = default;
};
//カードのリンクの頭
struct Site {
	std::string web_base;
};
struct Asker {
	std::string id;
	bool verified = false;
};
struct MayAnswer {
	std::vector<std::uint8_t> row;	//この人が答えられるか
};

// 待ちの MONAD
Waiting judge(const Seen& seen, const Time& time);
// カードの MONAD
Item write_item(const Seen& seen, const Waiting& waiting, const Site& site);
std::optional<Settled> due(const harmony::Mark& mark, const Settled& last, const Time& time);
Deeds settle(const std::vector<Item>& wanted, const Rows& order, const KeptCards& kept, const Time& time);
// 一覧の MONAD
std::string write_run_line(const Seen& seen, const Waiting& waiting);
Rows newest_first(const Rows& order, const std::vector<Seen>& seen);
std::string join_runs(const std::vector<std::string>& text, const Rows& open, const Rows& ended);
Question write_question(const Seen& seen, const Waiting& waiting);
std::string join_questions(const std::vector<Question>& lines, const Rows& order, const Asker& asker, const MayAnswer& may);

} // namespace concordia::ana::surface::monad
