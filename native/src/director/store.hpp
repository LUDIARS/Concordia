// Domain: director-patrol
// Director の案件・工程・判断の表 (TS 版 src/director/repo.ts の写し。計画の決定 71)。
//   表は TS 版と同じ形: director_cases・director_steps・director_decisions。run・PR・確認の正本はほかにあり、ここは参照だけを持つ。
// 書くのは store.write の中の Tx、読むのは Store。行は列の順の JSON。
// Thread-safety: org::Store が守る
#pragma once
#include "org/store.hpp"

namespace concordia::director {

using lapilli::json::Json;

void ensure_schema(lapilli::sqlite::Database& db);
const std::vector<std::string>& integer_columns();

void insert_case(org::Tx& tx, const Json& row, const std::vector<Json>& steps);
//案件が無ければ nullopt。sequence は末尾に採番する
std::optional<Json> append_step(org::Tx& tx, Json step);
std::optional<Json> find_case(org::Tx& tx, const std::string& id);
std::optional<Json> find_step(org::Tx& tx, const std::string& id);
std::vector<Json> list_steps(org::Tx& tx, const std::string& case_id);
std::vector<Json> list_decisions(org::Tx& tx, const std::string& case_id);
std::vector<Json> list_cases(org::Tx& tx, const std::optional<std::string>& team_id, std::int64_t limit);
//一覧の画面の形 [{case, steps}]。工程は公開してよい欄だけで、止まった理由は分類にする (引き継ぎの文は出さない)
Json cases_with_steps(org::Tx& tx, const std::optional<std::string>& team_id, std::int64_t limit);
//止まった工程・進まない案件・起動の予算を使い切った案件
Json issue_signals(org::Tx& tx, const std::string& team_id, double days, std::int64_t now, std::int64_t max_runs);

struct StepChange {
	std::string id;
	std::string status;
	std::optional<Json> note;	//無ければ変えない (null は消す)
	std::int64_t now = 0;
	std::optional<std::string> expected;	//今の状態がこれのときだけ書く
	std::optional<std::pair<std::string, std::string>> plan_answer;	//(判断の ID, 答え)
};
//書いた後の行。工程が無い・状態が違えば nullopt
std::optional<Json> update_step(org::Tx& tx, const StepChange& change);
//record は decision の JSON (facts・options・genius_cards は配列)
void insert_decision(org::Tx& tx, const Json& record);

std::int64_t stall_ticks(org::Tx& tx, const std::string& case_id);
void set_stall_ticks(org::Tx& tx, const std::string& case_id, std::int64_t ticks);	//updated_at は動かさない
std::vector<std::string> teams_with_cases(org::Tx& tx);

} // namespace concordia::director
