// Domain: service-chain
// サービス間の通信の組み立てと寿命。入口 (ServiceLink)・資格 (ServiceToken)・控え (OperationLedger)・操作 (ServiceOperations) を持つ。
#pragma once
#include "chain/link_config.hpp"
#include "chain/operation_ledger.hpp"
#include "chain/service_link.hpp"
#include "chain/service_operations.hpp"
#include "chain/service_token.hpp"

#include <lapilli/sqlite.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <string>

namespace concordia::chain {

//Thread-safety: thread-safe
class Runtime {
public:
	//始められなければ理由 (秘密の値は載せない)
	static std::expected<std::unique_ptr<Runtime>, std::string> start(const LinkConfig& config, lapilli::sqlite::Database db,
		std::function<void(const std::string&)> log);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	//Excubitor への仕事の口。Runtime より長く持たない
	excubitor::ServiceWork& excubitor() { return *operations_; }
	//待っている操作を起こして (続きは次の起動で行う)、接続を閉じる。使っている糸を止める前に呼ぶ。重ねて呼んでよい
	void stop();

private:
	Runtime(std::unique_ptr<ServiceLink> link, std::unique_ptr<ServiceToken> token, std::unique_ptr<OperationLedger> ledger);

	std::unique_ptr<ServiceLink> link_;
	std::unique_ptr<ServiceToken> token_;
	std::unique_ptr<OperationLedger> ledger_;
	std::unique_ptr<ServiceOperations> operations_;
};

} // namespace concordia::chain
