// Domain: ana-engine
// 人の答えを、判断、許可、実行の 3 人の持ち主に分けた試作。今の実装は Engine::answer (decide.cpp) で、本番はそちらのまま。
// 判断は、答えと実行を見て自分を決める。許可は、付いた判断を見て自分を作る。実行は、付いた判断を見て自分の行き先を決める。だれも相手の値を書かない。
// つなぐのは宣言 monad/harmony/workflow-answer.harmony.json。台帳への書き込みは試作していない (依頼を作る先はエンジンの仕事のまま)。
#pragma once
#include "ana/engine/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::ana::monad {

struct Time {
	std::int64_t now_ms = 0;
};
//人の答え。外から来た値で、だれも書き換えない
struct Reply {
	std::int64_t rev = 1;
	DecisionChoice choice = DecisionChoice::hold;
	Person person;
};
//答えた人にできる事。役割の表は外の物なので、端が言う
struct Rights {
	bool may_decide = false, may_operate = false;
};
//答えの時に見える物
struct Question {
	std::vector<Decision> versions;	//同じ判断の、版ごとの記録。古い順
	Run run;
	FlowState state;	//実行が今いる工程
	std::string task_revision, policy_rev, role;	//今の値。判断が開いた時と違えば、聞き直す
	std::string approval_id;	//許可することになった時の ID
};
//答えの結果。next は判断の次の値で、変わらなければ空
struct Weighed {
	AnswerOutcome outcome = AnswerOutcome::not_found;
	std::string message;
	std::optional<Decision> next, again;	//again は、聞き直す新しい版
};
//実行の行き先。to が空なら、今の工程のまま (依頼を出すか、新しい版の答えを待つ)
struct Move {
	RunStatus status = RunStatus::running;
	std::string to;
	bool asks_service = false;
};

// 判断の MONAD
Weighed weigh(const Question& seen, const Reply& reply, const Rights& rights, const Time& time);
std::optional<Decision> retire(const Decision& own, const Run& run);	//実行が終わっていたら、答えを待つのをやめる
// 許可の MONAD
std::optional<Approval> grant(const Question& seen, const Weighed& weighed, const Time& time);
// 実行の MONAD
std::optional<Move> follow(const Question& seen, const Weighed& weighed);

} // namespace concordia::ana::monad
