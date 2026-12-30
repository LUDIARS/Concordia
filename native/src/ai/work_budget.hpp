// Domain: org-key-budget
// 委託する「考える仕事」の費用を、Cc 自身の予算 (ai/budget.hpp) で確かめる。
//   - 予約するのは、その仕事に許した一番大きい量 (入力・出力・Web の回数) を、役割のモデルの単価で数えた額
//   - 精算は、環境の Nexus が返した使用量と、実際に答えたモデルの単価で行う。どちらかが分からなければ、予約した額のまま
// Thread-safety: thread-safe (BudgetStore と同じ)
#pragma once
#include "ai/budget.hpp"
#include "thinking/budget.hpp"

#include <map>
#include <string>

namespace concordia::ai {

//役割からモデルの ID。見積もりに使う。環境の CONCORDIA_AI_MODEL_<役割> が既定より優先
std::map<std::string, std::string> default_models();

class WorkBudget : public thinking::Budget {
public:
	//models は役割からモデルの ID
	WorkBudget(BudgetStore& store, std::map<std::string, std::string> models) : store_(store), models_(std::move(models)) {}

	std::optional<std::string> refusal() override;
	[[nodiscard]] Json estimate(const thinking::Work& work) const override;
	thinking::Hold reserve(const std::string& feature, const Json& estimate, std::int64_t ttl_ms) override;
	void settle(const std::string& id, const std::string& model, const Json& usage) override;
	void release(const std::string& id) override { store_.release(id); }

private:
	BudgetStore& store_;
	std::map<std::string, std::string> models_;
};

} // namespace concordia::ai
