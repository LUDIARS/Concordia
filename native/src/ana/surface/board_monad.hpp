// Domain: ana-engine
// ワークフローの画面 (実行と判断の一覧) と判断カードを、窓の無い行動 (MONAD) に分けた試作。本番は cards.cpp と views.cpp のまま。
// ここの関数は、渡された値だけを見て、自分の値の変わる分だけを返す。DB、時計、記録を呼ばない (CTest の concordia.monad.board_windowless)。
// つなぐのは宣言 monad/harmony/workflow-board.harmony.json。端は board_edges.hpp。
//   持ち主: 実行と判断は運営エンジン (ここでは見るだけ)、待ちは待ちの MONAD、カードはカードの MONAD、一覧の行は一覧の MONAD
//   相手が変わったかは、相手の印 (changed_at) を見て自分で気付く。どこまで見たかも自分で持つ
#pragma once
#include "ana/ledger/records.hpp"
#include "control_cards/card.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana::surface::monad {

using Row = std::uint32_t;
using Mark = std::uint64_t;	//変わるたびに 1 つ増える

inline constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max();
inline constexpr std::int64_t kCardsEveryMs = 60000;	//何も変わらなくても、自分のカードを見直す間隔 (今の kCardsEvery と同じ)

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
struct RunsChange {
	std::vector<Row> rows;
	std::vector<std::optional<RunSeen>> seen;	//空なら、もう開いていない
	bool moved = false;	//並びも変わった
	std::vector<Row> order, questions;	//台帳の順。開いている実行と、開いている判断
};
//エンジンが持つ値の写し。行は実行 1 件で、空いた行は使い回す
struct Runs {
	std::vector<Mark> changed_at;
	std::vector<std::int64_t> late_at;	//これを過ぎたら遅れている。進んでいない物は kNever
	std::vector<std::optional<RunSeen>> seen;
	std::vector<Row> order, questions;
	Mark mark = 0;
	void take(RunsChange&& change);
};

//人を待っているか
enum Wait : std::uint8_t { kLate = 1, kNeedsPerson = 2, kAnswer = 4 };
struct WaitsChange {
	std::vector<Row> rows;
	std::vector<std::uint8_t> what;
	Mark seen_runs = 0;
};
struct Waits {
	std::vector<Mark> changed_at;
	std::vector<std::uint8_t> what;	//Wait の組
	Mark mark = 0, seen_runs = 0;
	void take(WaitsChange&& change);
};

//この実行のために出したいカード。1 つの実行に多くて 1 枚
struct ItemsChange {
	std::vector<Row> rows;
	std::vector<std::optional<control_cards::CardSourceItem>> items;
	bool shown = false;	//人に見える所が変わった
	Mark seen_waits = 0;
};
struct Settled {
	Mark mark = 0;
	std::int64_t at = 0;
};
struct Items {
	std::vector<std::optional<control_cards::CardSourceItem>> wanted;
	Mark mark = 1, seen_waits = 0;
	Settled settled;
	void take(ItemsChange&& change);
	void take(const Settled& change) { settled = change; }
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

//画面に出す 1 行ずつ。JSON の文字のまま持つ
struct LinesChange {
	std::vector<Row> rows;
	std::vector<std::string> text;
	std::vector<std::string> role, project;	//判断の一覧だけ
	std::optional<std::vector<Row>> order;
	Mark seen_waits = 0, seen_runs = 0;
};
struct Lines {
	std::vector<std::string> text, role, project;
	std::vector<Row> order;
	Mark seen_waits = 0, seen_runs = 0;
	void take(LinesChange&& change);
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
WaitsChange judge(const Runs& runs, const Waits& own, const Time& time);
// カードの MONAD
ItemsChange write_items(const Runs& runs, const Waits& waits, const Items& own, const Site& site);
std::optional<Settled> due(const Items& own, const Time& time);
Deeds settle(const Items& own, const Runs& runs, const KeptCards& kept, const Time& time);
Settled remember(const Settled& done);
// 一覧の MONAD
LinesChange write_run_lines(const Runs& runs, const Waits& waits, const Lines& own);
LinesChange write_question_lines(const Runs& runs, const Waits& waits, const Lines& own);
std::string join_runs(const Lines& open, const Runs& ended, const Lines& ended_lines);
std::string join_questions(const Lines& own, const Asker& asker, const MayAnswer& may);

} // namespace concordia::ana::surface::monad
