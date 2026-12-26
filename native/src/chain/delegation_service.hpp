// Domain: service-chain
// ほかのサービスから委託を受ける操作 (delegation_contract.hpp) を、Celeritas の Node に載せる。記録と状態は delegation::Desk が持つ。
// 使い方: operations を Node に渡し、委託の窓口ができたら attach で渡す (それまでは「やり直してよい」で断る)。
//   窓口の状態が変わるたびに changed を呼ぶ。止めるときは、Node を止めてから stop を呼ぶ
// 見守り (watch) のチェーンは、委託が終わるのを待つだけで、何も保存しない。Concordia が止まれば消え、呼んだ側が見守り直す。
#pragma once
#include "chain/delegation_contract.hpp"
#include "delegation/desk.hpp"

#include <celeritas/chain_service.hpp>
#include <celeritas/node.hpp>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::chain {

//サービスに見せる形
lapilli::Json delegation_json(const delegation::Delegation& item);

struct DelegationServiceOptions {
	//そのサービスに、その権限が登録されているか (ServiceTrust::has_scope)
	std::function<bool(std::string_view service, std::string_view scope)> has_scope;
	std::function<void(const std::string&)> log;	//中身は渡さない
	std::int64_t watch_timeout_ms = kWatchTimeoutMs;
};

//Thread-safety: thread-safe。鍵の順は mutex_ → 窓口。だから窓口は、自分の鍵を放してから changed を呼ぶ
class DelegationService {
public:
	explicit DelegationService(DelegationServiceOptions options);
	~DelegationService();
	DelegationService(const DelegationService&) = delete;
	DelegationService& operator=(const DelegationService&) = delete;

	//一度だけ呼ぶ
	[[nodiscard]] std::vector<celeritas::Operation> operations();
	//desk は stop まで生かす
	void attach(delegation::Desk& desk) { desk_.store(&desk); }
	void changed(const delegation::Delegation& item);
	void stop();

private:
	using Answered = std::expected<lapilli::Json, celeritas::Refusal>;
	using Handler = Answered (DelegationService::*)(const std::string& service, const lapilli::Json& params);
	celeritas::Operation single(std::uint16_t number, const char* scope, Handler run);
	celeritas::ChainEntrance watch_entrance();

	Answered submit(const std::string& service, const lapilli::Json& params);
	Answered read(const std::string& service, const lapilli::Json& params);
	Answered withdraw(const std::string& service, const lapilli::Json& params);

	std::optional<celeritas::Refusal> check_watch(const celeritas::Request& request);
	void begin_watch(const portus::ChainKey& key, const celeritas::Request& request);
	void stop_watch(const portus::ChainKey& key);

	struct Watch {
		portus::ChainKey key;
		std::int64_t shown_at = 0;	//最後に見せた委託の updated_at
		delegation::Progress shown;
	};
	//見せて、チェーンが終わったら true
	bool show(Watch& watch, const delegation::Delegation& item, bool first);

	DelegationServiceOptions options_;
	std::atomic<delegation::Desk*> desk_{nullptr};
	std::mutex mutex_;
	std::map<std::string, std::vector<Watch>> watches_;	//委託の番号 → 見守り
	celeritas::ChainService chains_;	//最初に壊す (止める仕事を mutex_ と watches_ に出す)
};

} // namespace concordia::chain
