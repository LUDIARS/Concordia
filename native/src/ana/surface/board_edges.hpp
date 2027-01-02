// Domain: ana-engine
// ワークフローの画面と判断カードの試作の端。DB、時計、カードの書き込み、役割の設定は、ここだけが呼ぶ。判断はしない (board_monad.hpp)。
#pragma once
#include "ana/surface/board_monad.hpp"
#include "control_cards/repository.hpp"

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
	BoardEdges(lapilli::sqlite::Database ledger, lapilli::sqlite::Database cards, BoardPorts ports);

	Time clock() { return Time{ports_.now()}; }
	Site site() { return Site{ports_.web_base}; }
	RunsChange look();	//開いている実行。前に見た時から変わった物だけ
	RunsChange look_ended(const std::int64_t& limit);	//新しい方から limit 件の中の、終わった実行
	KeptCards read_cards();
	void keep_cards(const Deeds& deeds);
	MayAnswer may_answer(const Asker& asker, const Lines& questions);

private:
	//見た文字をそのまま覚えておき、同じなら読み解かない
	struct Raw {
		std::string run, work, decision;
		friend bool operator==(const Raw&, const Raw&) = default;
	};
	struct Shelf {
		std::unordered_map<std::string, Row> rows;	//実行の ID → 行
		std::vector<Raw> raw;
		std::vector<std::string> waiting;	//今の工程の判断の鍵
		std::vector<std::uint8_t> unread;	//機能の宣言を、まだ引けていない
		std::vector<Row> spare;
		std::int64_t version = 0;
	};
	std::int64_t version();
	std::shared_ptr<const FlowDefinition> flow(const std::string& digest);
	RunSeen parse(Shelf& shelf, Row row, const std::unordered_map<std::string, std::string>* decisions);
	static Row row_of(Shelf& shelf, const std::string& id);
	//変わった行だけを読み解いて out に足す
	void compare(Shelf& shelf, Row row, std::string run, std::string work, const std::unordered_map<std::string, std::string>& decisions, RunsChange& out);

	lapilli::sqlite::Database ledger_, cards_;
	BoardPorts ports_;
	std::unordered_map<std::string, std::shared_ptr<const FlowDefinition>> flows_;
	Shelf open_, ended_;
	std::int64_t ended_limit_ = -1;
};

} // namespace concordia::ana::surface::monad
