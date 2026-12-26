// Domain: daily-goal-run
// 進み具合の判定の扱い (TS 版 src/daily-goal-run/{judgment-policy,stop-policy,alert-policy}.ts)。
//   - AI の答えは信用しない。知らない状態は捨て、根拠は Cc が集めた証跡に実在するキーだけを残す。根拠の無い「到達」は「見込みあり」に落とす
//   - 知らせるのは遅れ気味・停滞のときだけ。1 続きの不調につき最初の 1 回と、3 時間続いたときの 1 回まで (CC-DG-INV-12)
// Thread-safety: 純関数だけ
#pragma once
#include "daily_goals/domain.hpp"

namespace concordia::daily_goals {

//raw は AI の答え {verdict, reason, acceptance: [{index, outlook, refs}]}。使えなければ nullopt
std::optional<Judgment> normalize_judgment(const Json& raw, const std::vector<std::string>& acceptance, const Evidence& evidence);

struct Reached {
	bool reached = false;	//受入条件の全部に実在の証跡がある
	Json progress = Json::object();	//受入条件 → 証跡のキー
};
Reached reached_by(const std::vector<std::string>& acceptance, const Judgment& judgment);

//前回の確認 (無ければ登録) から minutes 分たったか
bool is_checkpoint_due(const Goal& goal, const std::optional<std::int64_t>& last_at, std::int64_t now, std::int64_t minutes);

struct AlertState {
	std::optional<std::int64_t> streak_since;	//続いている不調の始まり
	std::int64_t count = 0;	//その不調で知らせた回数
	bool operator==(const AlertState&) const = default;
};
struct AlertDecision {
	std::optional<std::string> kind;	//知らせるなら first か repeat
	AlertState next;
};
AlertDecision decide_alert(const AlertState& state, std::string_view verdict, std::int64_t now);

} // namespace concordia::daily_goals
