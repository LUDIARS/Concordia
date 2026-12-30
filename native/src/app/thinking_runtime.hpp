// Domain: runtime-orchestration
// 考える仕事の台帳 (spec/feature/delegated-thinking.md) を、ワーカーの公開の道 (spec/feature/worker-gate.md) につなぐ所。
// CONCORDIA_DELEGATED_THINKING=1 のときだけ作る。作らなければ、ワーカーには 503 thinking_not_open と答える。
// 機能の仕事はまだここへ頼まない。頼む機能ができたら ledger() を渡す。
// Thread-safety: 作る・serve は起動の糸から 1 度だけ。ほかはどの糸からもよい
#pragma once
#include "org/store.hpp"
#include "session_runs/answers.hpp"
#include "thinking/ledger.hpp"

#include <functional>
#include <string>

namespace concordia::app {

class ThinkingRuntime {
public:
	ThinkingRuntime(lapilli::sqlite::Database db, org::Clock clock, std::function<void(const std::string&)> log);

	//使えるトークンの一覧 (worker_gate::Tokens::view)。考える仕事を任せた物が 1 つも無ければ、頼まれても断る。
	//呼ぶまでは、どの仕事も断る。一覧の持ち主は、頼む機能より後に止める
	void serve(std::function<lapilli::Json()> tokens);
	thinking::Ledger& ledger() { return ledger_; }

	//ワーカーが運んだ本文 (cc-thinking/1 の params) への答え。worker は、道が確かめた名前
	session_runs::CallAnswer carry(const std::string& worker, const std::string& body);

private:
	std::function<lapilli::Json()> tokens_;
	thinking::Ledger ledger_;
};

} // namespace concordia::app
