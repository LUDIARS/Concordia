// Domain: ana-engine
// 計測: 台帳の履歴だけから作る (CC-ANA §5.4)。I/O は持たない。
//   - 数えるのは [since, until) の出来事。待ち時間と処理の時間は、終わりがこの間に入ったものを数え、始まりは前でもよい
//   - 成功・失敗・取消・期限切れを合わせた「完了率」は作らない
//   - トークン・費用は台帳に無いので、0 と書かずに unmeasured に名前を出す
#pragma once
#include "ana/ledger/store.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace concordia::ana::surface {

class Metrics {
public:
	Metrics(std::int64_t since, std::int64_t until) : since_(since), until_(until) {}
	//古い順に渡す。since より前のものも、始まりの時刻を知るために渡す
	void add(const HistoryEntry& entry);
	[[nodiscard]] Json result() const;

private:
	std::int64_t since_;
	std::int64_t until_;
	std::map<std::string, std::int64_t> counts_;	//種類 → 件数
	std::map<std::string, std::int64_t> held_;	//保留の理由 → 件数
	std::int64_t reissued_ = 0;
	std::int64_t queries_ = 0;
	std::map<std::string, std::int64_t> opened_;	//判断の版 → 開いた時刻
	std::map<std::string, std::int64_t> sent_;	//kick → 送った時刻
	std::set<std::string> dropped_;	//受け付けられていないと確かめた kick
	std::vector<std::int64_t> waits_;
	std::vector<std::int64_t> works_;
};

} // namespace concordia::ana::surface
