// Domain: service-chain
// 管制の側: ワーカー用 Cc からの取り次ぎ (run_relay_contract.hpp) を受け、台帳の口と同じ答えを返す。
// 確かめる順: ワーカーの権限 (Cernere の登録) → そのワーカーに任せた拠点か → 拠点のトークン・交換用の資格・鍵 (台帳)。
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
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;	//資格も中身も渡さない
	};
	//台帳と拠点。Node を止めるまで生かす
	struct Desk {
		session_runs::Ledger* ledger = nullptr;
		federation::SitesRepo* sites = nullptr;
	};
	explicit RunRelayService(Options options) : options_(std::move(options)) {}

	[[nodiscard]] std::vector<celeritas::Operation> operations();
	void attach(const Desk& desk);
	//画面に見せる一覧 [{service, sites, lastSeenAt}]。最後に届いた時刻だけで、今つながっているとは言わない
	[[nodiscard]] lapilli::Json workers() const;

	//運び方を外した答え。試験からも呼ぶ
	session_runs::CallAnswer launcher(const std::string& worker, const lapilli::Json& params);
	session_runs::CallAnswer attempt(const std::string& worker, const lapilli::Json& params);

private:
	using Handler = session_runs::CallAnswer (RunRelayService::*)(const std::string& worker, const lapilli::Json& params);
	celeritas::Operation operation(std::uint16_t number, Handler run);
	[[nodiscard]] bool serves(const std::string& worker, const std::string& site) const;

	Options options_;
	std::atomic<session_runs::Ledger*> ledger_{nullptr};
	std::atomic<federation::SitesRepo*> sites_{nullptr};
	mutable std::mutex mutex_;
	std::map<std::string, std::int64_t, std::less<>> seen_;
};

} // namespace concordia::chain
