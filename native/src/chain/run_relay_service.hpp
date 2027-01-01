// Domain: service-chain
// 管制の側: ワーカー用 Cc からの取り次ぎ (run_relay_contract.hpp) を受け、台帳の口と同じ答えを返す。
// 確かめる順: ワーカーの権限 (Cernere の登録) → そのワーカーに任せた拠点か → 拠点のトークン・交換用の資格・鍵 (台帳)。
// 新しい起動の許しは、Cernere とつながっている間だけ出す (切れていれば 503 waiting_for_authority)。報告と結果は、切れていても受ける。
// 公開の道 (worker_gate/gate.hpp) も、相手を自分で確かめた後に answer を呼ぶ。答えはどの道でも同じ。
// 使い方: operations を Node に渡し、台帳ができたら attach する (それまでは「やり直してよい」で断る)。
#pragma once
#include "chain/run_relay_contract.hpp"
#include "federation/sites_repo.hpp"
#include "session_runs/answers.hpp"

#include <celeritas/operation.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chain {

//ワーカーの名前 → 取り次いでよい拠点
using WorkerSites = std::map<std::string, std::set<std::string>, std::less<>>;

//Thread-safety: thread-safe
class RunRelayService {
public:
	struct Options {
		std::function<bool(std::string_view service, std::string_view scope)> has_scope;
		WorkerSites workers;
		//その場で変わる登録 (worker_gate/tokens.hpp) を見るとき。渡せば workers は使わない
		std::function<bool(const std::string& worker, const std::string& site)> serves{};
		//いま Cernere とつながっているか。新しい起動の許し (launch と claim) は、これが true の間だけ出す。無ければ出さない
		std::function<bool()> authority_open;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;	//資格も中身も渡さない
	};
	//台帳と拠点。Node を止めるまで生かす
	struct Desk {
		session_runs::Ledger* ledger = nullptr;
		federation::SitesRepo* sites = nullptr;
		//子の状態と判定の記録を受ける所。無ければ 503。台帳は使わない
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> state{};
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> harness{};
		//考える仕事の台帳 (thinking::Ledger::answer)。本文は {op, …}。ここでは読まない
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> think{};
		//オートループの頼み (契約 cc-loop/1)。ここでは読まない
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> loop{};
		//審査の頼みの台帳 (review_relay::Ledger::answer)。ここでは読まない
		std::function<session_runs::CallAnswer(const std::string& worker, const std::string& body)> review{};
	};
	explicit RunRelayService(Options options) : options_(std::move(options)) {}

	[[nodiscard]] std::vector<celeritas::Operation> operations();
	void attach(const Desk& desk);
	//画面に見せる一覧 [{service, sites, lastSeenAt}]。最後に届いた時刻だけで、今つながっているとは言わない
	[[nodiscard]] lapilli::Json workers() const;

	//要求 1 つに答える。相手 (worker) と、その権限は、運ぶ側が先に確かめる。形の違う要求は 400、台帳を使えなければ 503
	session_runs::CallAnswer answer(RelayCall call, const std::string& worker, const lapilli::Json& params);
	//運び方を外した答え。試験からも呼ぶ
	session_runs::CallAnswer launcher(const std::string& worker, const lapilli::Json& params);
	session_runs::CallAnswer attempt(const std::string& worker, const lapilli::Json& params);

private:
	celeritas::Operation operation(std::uint16_t number, RelayCall call);
	session_runs::CallAnswer carried(RelayCall call, const std::string& worker, const lapilli::Json& params);
	//中身を読まずに渡す
	session_runs::CallAnswer handed(RelayCall call, const std::string& worker, const lapilli::Json& params);
	//新しい起動を許してよいか
	[[nodiscard]] bool may_start() const { return options_.authority_open && options_.authority_open(); }
	[[nodiscard]] bool serves(const std::string& worker, const std::string& site) const;

	Options options_;
	Desk desk_;	//ledger_ を入れる前に入れ、後は変えない
	std::atomic<session_runs::Ledger*> ledger_{nullptr};
	std::atomic<federation::SitesRepo*> sites_{nullptr};
	mutable std::mutex mutex_;
	std::map<std::string, std::int64_t, std::less<>> seen_;
};

} // namespace concordia::chain
