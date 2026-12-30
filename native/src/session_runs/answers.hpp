// Domain: session-runs
// 起動役とランナーの口の答え (spec/feature/session-runs.md 第 8 章)。どの道で届いても同じ答えにするため、運び方 (HTTP・ワーカーの取り次ぎ) は知らない。
// 相手がだれか (拠点のトークン、接続の相手) は、運ぶ側が先に確かめる。
// Thread-safety: 状態を持たない関数だけ (Ledger が自分で守る)。台帳を使えなければ throw する
#pragma once
#include "session_runs/calls.hpp"
#include "session_runs/ledger.hpp"

#include <string>
#include <string_view>

namespace concordia::session_runs {

//HTTP の status と本文
struct CallAnswer {
	int status = 200;
	Json body;
};
CallAnswer error_answer(int status, std::string_view error);

CallAnswer answer_launcher(Ledger& ledger, LauncherCall call, const std::string& site_id, const std::string& body);
//proof は、claim なら交換用の資格、ほかは鍵の値。空なら 401
CallAnswer answer_attempt(Ledger& ledger, AttemptCall call, const std::string& proof, const std::string& body);
//割り当てた先のワーカーが、預かった結果を届ける (ランナーはもう居ない)。worker は接続で確かめた名前。その環境の試行でなければ 401
CallAnswer answer_recovered(Ledger& ledger, const std::string& worker, const std::string& body);

} // namespace concordia::session_runs
