// Domain: service-chain
// 仕事の口 (excubitor/service_work.hpp) の実装。サービスの起動・停止・再起動を、Excubitor の Execute で頼む。操作の名前・引数・答えの形の正本は Excubitor の spec/interface/service-control.md。
//   - 使えるようになったかは、succeeded だけで決める (Excubitor が死活を 3 回確かめてから成功にする)
//   - ほかの操作が動いていれば (BUSY)、その終わりを待って、新しい kick で頼み直す
#pragma once
#include "chain/execute.hpp"
#include "chain/follower.hpp"
#include "chain/operation_ledger.hpp"

#include <celeritas/node.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::chain {

lapilli::Json to_json(const excubitor::WorkResult& result);
//控えから読む。知らない形なら unknown
excubitor::WorkResult work_result(const lapilli::Json& value);

struct ServiceOperationsOptions {
	std::string tenant;
	std::string project;
	FollowTiming timing;
	std::int64_t accept_ms = 30000;	//頼んでから、受け付けられるまでの期限
	std::int64_t answer_ms = 10000;	//Describe の答えを待つ長さ
	std::int64_t busy_retry_ms = 10000;	//ほかの操作の終わりを待つ間隔
	std::int64_t busy_give_up_ms = 1800000;	//Excubitor のビルドの上限 (30 分) と同じ
};

//Thread-safety: thread-safe (同じ仕事の同じ段を同時に呼ばない)
class ServiceOperations final : public excubitor::ServiceWork {
public:
	struct Deps {
		celeritas::Peer peer;
		std::function<std::string()> service_auth;
		std::function<void()> auth_refused;
		OperationLedger* ledger = nullptr;
		std::function<std::int64_t()> now_ms;
		std::function<std::string()> new_id;
		std::function<void(const std::string&)> log;
	};
	ServiceOperations(ServiceOperationsOptions options, Deps deps);

	std::string open(const std::string& kind, const lapilli::Json& input) override;
	excubitor::WorkResult operate(const std::string& work, const excubitor::WorkStep& order) override;
	void close(const std::string& work) override;
	std::vector<excubitor::Work> pending() override;

	//待っている operate を stopped で返させる。この後の operate も stopped。重ねて呼んでよい
	void stop();

private:
	struct Declared {
		std::string decl_rev;
		std::int64_t revision = 1;
		std::map<std::string, ana::Action> actions;
	};
	//一回頼んだ答え。何も始まっていないときは、busy なら間を置いて、again なら一度だけすぐに、頼み直してよい
	struct Attempt {
		excubitor::WorkResult result;
		bool busy = false;
		bool again = false;
		bool accepted = false;	//受け付けられて、終わりまで聞いた
	};
	//次に頼むときの識別。previous_kick は、前の物が受け付けられなかったときだけ
	struct Next {
		std::string idem;
		std::optional<std::string> previous_kick;
	};
	std::optional<Declared> declared(const std::string& run, std::string& reason);
	std::optional<Attempt> begin(const Start& start, const excubitor::WorkStep& order, const Next& next, std::string& kick);
	Attempt pursue(const OperationLedger::Operation& operation, bool fresh);
	excubitor::WorkResult conclude(const OperationLedger::Operation& operation, const Followed& followed) const;
	bool pause(std::int64_t ms);
	void log(const std::string& message) const;

	const ServiceOperationsOptions options_;
	const Deps deps_;
	StopSwitch stop_;
	std::mutex mutex_;
	std::optional<Declared> declared_;	//最後に受け取った宣言
};

} // namespace concordia::chain
