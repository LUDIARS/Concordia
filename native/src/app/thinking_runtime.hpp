// Domain: runtime-orchestration
// 考える仕事の台帳 (spec/feature/delegated-thinking.md) の組み立て。CONCORDIA_DELEGATED_THINKING=1 のときだけ作り、
// AI を使う機能へ ledger() を渡す。切のときに機能へ渡すのは thinking::OffDesk。
// 環境から仕事を受ける道は、serve でつなぐ。つなぐまでは、受ける環境が無い (closed) と答え、機能は待つか、その理由を見せる。
// Thread-safety: 作る・serve は起動の糸から 1 度だけ。ほかはどの糸からもよい
#pragma once
#include "session_runs/answers.hpp"
#include "thinking/ledger.hpp"

#include <functional>
#include <string>

namespace concordia::app {

class ThinkingRuntime {
public:
	//budget は無くてもよい (そのときは費用を確かめない)
	ThinkingRuntime(lapilli::sqlite::Database db, org::Clock clock, thinking::Budget* budget, std::function<void(const std::string&)> log);

	//使えるトークンの一覧 (worker_gate::Tokens::view)。考える仕事を任せた物が 1 つも無ければ、受ける環境が無い (closed) と答え、機能は待つか、その理由を見せる。
	//呼ぶまでも同じ。一覧の持ち主は、頼む機能より後に止める
	void serve(std::function<lapilli::Json()> tokens);
	thinking::Ledger& ledger() { return ledger_; }

	//ワーカーが運んだ本文 (cc-thinking/1 の params) への答え。worker は、道が確かめた名前
	session_runs::CallAnswer carry(const std::string& worker, const std::string& body);

private:
	std::function<lapilli::Json()> tokens_;
	thinking::Ledger ledger_;
};

} // namespace concordia::app
