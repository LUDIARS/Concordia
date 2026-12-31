// Domain: worker-gate
// 公開の道の組み立てと寿命。トークンの登録簿 (Tokens)・台帳への答え (chain::RunRelayService)・専用の口 (Gate) を持つ。
// Thread-safety: 作る・start・stop は起動と停止の糸から。ほかはどの糸からもよい
#pragma once
#include "chain/run_relay_service.hpp"
#include "http/worker_token_routes.hpp"
#include "worker_gate/config.hpp"
#include "worker_gate/gate.hpp"
#include "worker_gate/token_requests.hpp"
#include "worker_gate/tokens.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <string>

namespace concordia::worker_gate {

class Runtime {
public:
	struct Parts {
		session_runs::Ledger* ledger = nullptr;	//どれも stop まで生かす
		federation::SitesRepo* sites = nullptr;
		//子の状態と判定の記録を受ける所 (chain::RunRelayService::Desk)。無ければ 503
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> state{};
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> harness{};
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> think{};	//考える仕事の台帳
		std::function<session_runs::CallAnswer(const std::string& site, const std::string& body)> loop{};	//オートループ (http/loop_call.hpp)。拠点は、トークンに任せた物
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> review{};	//審査の頼みの台帳
		chain::WorkerSites others{};	//ほかの道のワーカー。名前と拠点を重ねない
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Runtime(lapilli::sqlite::Database db, const GateConfig& config, const Parts& parts);
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	std::uint16_t start() { return gate_.start(); }
	void stop() { gate_.stop(); }
	Tokens& tokens() { return tokens_; }
	Gate& gate() { return gate_; }
	TokenRequests& requests() { return requests_; }

private:
	//任せたワーカーの頼みだけを、任せた拠点の物として渡す
	session_runs::CallAnswer loop(const Parts& parts, const std::string& worker, const std::string& body);

	Tokens tokens_;
	TokenRequests requests_;
	chain::RunRelayService relay_;
	Gate gate_;
};

//人が使う口 (http/worker_token_routes.hpp) の関数。runtime より長く持たない
http::WorkerTokenRouteDeps token_routes(Runtime& runtime);

} // namespace concordia::worker_gate
