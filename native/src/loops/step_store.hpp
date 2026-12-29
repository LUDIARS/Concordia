// Domain: workflow-loops
// 段が移るたびに 1 行足すだけの表 loop_steps (spec/feature/workflow-loops.md 第 3 章)。
//   題・本文・人の名前・拠点の名前は持たない。90 日で消す。同じ移りは (workflow, run_key, turn) の一意の鍵で 1 度だけ残る。
// 作るのは CONCORDIA_LOOPS=1 のときだけ。ほかの表は読みも書きもしない。
// Thread-safety: thread-safe (org::Store が守る)。
#pragma once
#include "loops/transition.hpp"
#include "org/store.hpp"

#include <map>
#include <string>
#include <vector>

namespace concordia::loops {

inline constexpr std::int64_t kKeepDays = 90;

void ensure_schema(lapilli::sqlite::Database& db);

class StepStore {
public:
	explicit StepStore(lapilli::sqlite::Database db);

	using Latest = std::map<std::string, Recorded, std::less<>>;	//鍵 → 最後の行
	//移った物だけを足し、足した後の最後の行を返す。1 件も移っていなければ書かない
	Latest record(const Workflow& workflow, const std::vector<Item>& items, std::int64_t now_ms);
	std::vector<Recorded> history(std::string_view workflow, const std::string& key);	//古い順
	//鍵の頭が family の物を合わせた、終わった周 (スプリントは 1 本ごとに鍵が変わる)
	std::vector<PastLap> family_laps(std::string_view workflow, const std::string& family);
	std::int64_t sweep(std::int64_t now_ms);	//消した行数

private:
	Latest latest(org::Tx& tx, std::string_view workflow) const;
	org::Store store_;
};

} // namespace concordia::loops
