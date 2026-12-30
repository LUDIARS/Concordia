// Domain: federation
// 送り手の配分の口 (gen5::TaskDistributor) をタスク台帳につなぐ (計画の決定 21)。
// 台帳の状態を送り手の 4 つの状態へ読み替えるだけで、判断は持たない。
#pragma once
#include "federation/task_ledger.hpp"
#include "gen5/task_port.hpp"

namespace concordia::federation {

//台帳の行を送り手の状態へ (済み・失敗・断られた・待ち)
gen5::DistributedTaskStatus distributed_status_of(const TaskView& task);

class LedgerTaskDistributor final : public gen5::TaskDistributor {
public:
	explicit LedgerTaskDistributor(TaskLedger& ledger, TaskDataClass data_class = TaskDataClass::Internal)
		: ledger_(ledger), data_class_(data_class) {}
	std::string submit(const gen5::DistributedTaskRequest& request) override;
	std::optional<gen5::DistributedTaskStatus> status(const std::string& task_id) const override;

private:
	TaskLedger& ledger_;
	TaskDataClass data_class_;
};

} // namespace concordia::federation
