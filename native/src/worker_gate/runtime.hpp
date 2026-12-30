// Domain: worker-gate
// 公開の道の組み立てと寿命。任せる拠点 (Assignments)・台帳への答え (chain::RunRelayService)・専用の口 (Gate) を持つ。
// Thread-safety: 作る・start・stop は起動と停止の糸から。ほかはどの糸からもよい
#pragma once
#include "chain/run_relay_service.hpp"
#include "http/worker_node_routes.hpp"
#include "worker_gate/assignments.hpp"
#include "worker_gate/authority.hpp"
#include "worker_gate/config.hpp"
#include "worker_gate/gate.hpp"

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
		Authority authority;	//機械の身元の正本 (Cernere)
		chain::WorkerSites others;	//ほかの道のワーカー。名前と拠点を重ねない
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Runtime(lapilli::sqlite::Database db, GateConfig config, const Parts& parts);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	std::uint16_t start() { return gate_.start(); }
	void stop() { gate_.stop(); }
	Assignments& assignments() { return assignments_; }
	lapilli::Json workers() { return gate_.workers(); }

private:
	Assignments assignments_;
	chain::RunRelayService relay_;
	Gate gate_;
	std::function<void(std::function<void()>)> on_change_;
};

//管理の口 (http/worker_node_routes.hpp) が使う関数。runtime より長く持たない
http::WorkerNodeRouteDeps node_routes(Runtime& runtime);

} // namespace concordia::worker_gate
