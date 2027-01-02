// Domain: ana-engine
// ワークフローの画面と判断カードの試作の端。DB、時計、カードの書き込み、役割の設定は、ここだけが呼ぶ。判断はしない (board_monad.hpp)。
#pragma once
#include "control_cards/repository.hpp"
#include "workflow-board.harmony.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <unordered_map>

namespace concordia::ana::surface::monad {

//端の外とのつなぎ。BoardEdges より長く生きること
struct BoardPorts {
	std::function<std::shared_ptr<const Action>(const Pin&)> action;
	std::function<bool(const std::string& person, const std::string& role, const std::string& project)> has_role;
	control_cards::ControlCardRepository& cards;	//書く口は今の物。開いた時の知らせもここから出る
	std::function<std::string()> new_id;
	std::function<std::int64_t()> now;
	std::string web_base;
};

//Thread-safety: 1 本の糸から使う。2 つの接続は、この端だけの物を渡す (ほかの接続の書き込みは、DB の変わった印で気付く)
class BoardEdges {
public:
	BoardEdges(lapilli::sqlite::Database ledger, lapilli::sqlite::Database cards, BoardPorts ports)
		: ledger_(std::move(ledger)), cards_(std::move(cards)), ports_(std::move(ports)) {}

	Time clock() { return Time{ports_.now()}; }
	Site site() { return Site{ports_.web_base}; }
	RunsChange look();	//開いている実行。前に見た時から変わった物だけ
	RunsChange look_ended(const std::int64_t& limit);	//新しい方から limit 件の中の、終わった実行
	KeptCards read_cards();
	void keep_cards(const Deeds& deeds);
	MayAnswer may_answer(const Asker& asker, const std::vector<Question>& lines, const Rows& order);

private:
	using Texts = std::unordered_map<std::string, std::string>;	//鍵 → 記録の文字
	//見た文字をそのまま覚えておき、同じなら読み解かない
	struct Raw {
		std::string run, work, decision;
		std::string waiting;	//今の工程の判断の鍵
		bool open = false, here = false;	//here は、今の look で見えたか
		bool unread = false;	//機能の宣言を、まだ引けていない
	};
	std::int64_t version();
	std::shared_ptr<const FlowDefinition> flow(const std::string& digest);
	RunSeen parse(Raw& raw, const Texts& decisions);
	Row row_of(const std::string& id);
	//変わった行だけを読み解いて out に足す
	Row compare(const lapilli::sqlite::Statement& found, const Texts& decisions, RunsChange& out);

	lapilli::sqlite::Database ledger_, cards_;
	BoardPorts ports_;
	std::unordered_map<std::string, std::shared_ptr<const FlowDefinition>> flows_;
	std::unordered_map<std::string, Row> rows_;	//実行の ID → 行
	std::vector<Raw> raw_;
	Rows spare_;
	std::int64_t open_version_ = 0, ended_version_ = 0, ended_limit_ = -1;
};

} // namespace concordia::ana::surface::monad
