// Domain: runtime-orchestration
// 環境に委託する「考える仕事」の費用の予算 (計画の決定 71・92) の組み立て。予算の DB・期限切れの片づけ・上限に近づいた知らせを持つ。
// 管制は AI を呼ばず、AI の鍵も持たない。ここは数えて止めるだけ。
#pragma once
#include "ai/work_budget.hpp"
#include "http/ai_budget_routes.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct WorkBudgetRuntimeDeps {
	bool enabled = false;	//CONCORDIA_DELEGATED_THINKING=1
	std::optional<lapilli::sqlite::Database> db;	//無ければ予算を持てない
	std::map<std::string, std::string> models = ai::default_models();
	std::function<bool(const std::string&)> notify;	//管制のチャンネルへ。無ければ画面だけ
	std::function<void(const std::string&)> log;
};

class WorkBudgetRuntime {
public:
	explicit WorkBudgetRuntime(WorkBudgetRuntimeDeps deps);
	~WorkBudgetRuntime() { stop(); }

	//委託する仕事の費用を見る口。予算を持てなければ nullptr
	[[nodiscard]] thinking::Budget* budget() { return work_.get(); }
	[[nodiscard]] http::AiBudgetRouteDeps routes() { return {store_.get(), deps_.enabled}; }
	void start();
	void stop();

private:
	void tick();

	WorkBudgetRuntimeDeps deps_;
	std::unique_ptr<org::Store> rows_;
	std::unique_ptr<ai::BudgetStore> store_;
	std::unique_ptr<ai::WorkBudget> work_;
	std::unique_ptr<shared::Periodic> periodic_;
};

} // namespace concordia::app
