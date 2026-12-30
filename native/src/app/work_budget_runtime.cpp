// Domain: runtime-orchestration
#include "app/work_budget_runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <utility>

namespace concordia::app {

WorkBudgetRuntime::WorkBudgetRuntime(WorkBudgetRuntimeDeps deps) : deps_(std::move(deps)) {
	if (!deps_.db) return;
	ai::ensure_budget_schema(*deps_.db);
	rows_ = std::make_unique<org::Store>(std::move(*deps_.db), ai::budget_integer_columns());
	deps_.db.reset();
	store_ = std::make_unique<ai::BudgetStore>(*rows_, org::Clock{shared::now_ms, shared::random_uuid});
	work_ = std::make_unique<ai::WorkBudget>(*store_, deps_.models);
	if (deps_.enabled) periodic_ = std::make_unique<shared::Periodic>("work budget", std::chrono::minutes(5), [this] { tick(); }, deps_.log, true);
}

void WorkBudgetRuntime::start() {
	if (periodic_) periodic_->start();
}
void WorkBudgetRuntime::stop() {
	if (periodic_) periodic_->stop();
}

void WorkBudgetRuntime::tick() {
	if (const auto expired = store_->expire(); expired > 0 && deps_.log) deps_.log("budget: 精算できなかった予約 " + std::to_string(expired) + " 件を見積もり額で記録しました");
	for (const auto& text : store_->due_notices()) {
		if (deps_.notify && !deps_.notify(text) && deps_.log) deps_.log("budget: 予算の知らせを送れませんでした");
	}
}

} // namespace concordia::app
