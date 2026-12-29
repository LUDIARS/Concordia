// Domain: session-runs
// 起動役とランナーの口の答え (spec/feature/session-runs.md 第 8 章)。どの道で届いても同じ答えにするため、運び方 (HTTP・ワーカーの取り次ぎ) は知らない。
// 相手がだれか (拠点のトークン、接続の相手) は、運ぶ側が先に確かめる。
// Thread-safety: 状態を持たない関数だけ (Ledger が自分で守る)。台帳を使えなければ throw する
#pragma once
#include "session_runs/ledger.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace concordia::session_runs {

enum class LauncherCall { Reserved, Launch, Receipt };
enum class AttemptCall { Claim, Report, Finish };
//道の最後の 1 節と同じ名前。Reserved は "reserved"
std::string_view name_of(LauncherCall value);
std::string_view name_of(AttemptCall value);
std::optional<LauncherCall> parse_launcher_call(std::string_view text);
std::optional<AttemptCall> parse_attempt_call(std::string_view text);

//HTTP の status と本文
struct CallAnswer {
	int status = 200;
	Json body;
};
CallAnswer error_answer(int status, std::string_view error);

CallAnswer answer_launcher(Ledger& ledger, LauncherCall call, const std::string& site_id, const std::string& body);
//proof は、claim なら交換用の資格、ほかは鍵の値。空なら 401
CallAnswer answer_attempt(Ledger& ledger, AttemptCall call, const std::string& proof, const std::string& body);

} // namespace concordia::session_runs
