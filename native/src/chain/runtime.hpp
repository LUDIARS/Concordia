// Domain: service-chain
// サービス間の通信の組み立てと寿命。入口と資格 (ServiceLink)・控え (OperationLedger)・頼む操作 (ServiceOperations・RevisorOperations)・受ける操作 (DelegationService) を持つ。
#pragma once
#include "chain/delegation_service.hpp"
#include "chain/link_config.hpp"
#include "chain/operation_ledger.hpp"
#include "chain/revisor_operations.hpp"
#include "chain/service_link.hpp"
#include "chain/service_operations.hpp"

#include <lapilli/sqlite.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <string>

namespace concordia::chain {

//Thread-safety: thread-safe
class Runtime {
	//start だけが作れる印
	struct Started {
		explicit Started() = default;
	};

public:
	explicit Runtime(Started) {}
	//始められなければ理由 (秘密の値は載せない)。settled は revisor() の仕事が終わるたびに呼ぶ (呼び方は revisor_operations.hpp)
	static std::expected<std::unique_ptr<Runtime>, std::string> start(const LinkConfig& config, lapilli::sqlite::Database db,
		std::function<void(const std::string&)> log, pr::RevisorSettledHandler settled);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	//Excubitor への仕事の口。Runtime より長く持たない
	excubitor::ServiceWork& excubitor() { return *operations_; }
	//Revisor への仕事の口。頼まない設定なら nullptr
	RevisorOperations* revisor() { return revisor_.get(); }
	//委託を受ける口。受けない設定なら nullptr。窓口 (Desk) は stop まで生かす
	DelegationService* delegations() { return delegations_.get(); }
	//待っている操作を起こして (続きは次の起動で行う)、接続を閉じる。使っている糸を止める前に呼ぶ。重ねて呼んでよい
	void stop();

private:
	std::unique_ptr<DelegationService> delegations_;	//link_ が呼ぶので、link_ より長く生かす
	std::unique_ptr<ServiceLink> link_;
	std::unique_ptr<OperationLedger> ledger_;
	std::unique_ptr<ServiceOperations> operations_;
	std::unique_ptr<RevisorOperations> revisor_;
};

} // namespace concordia::chain
