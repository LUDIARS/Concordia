// Domain: runtime-orchestration
#include "app/ai_runtime.hpp"

#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <utility>

namespace concordia::app {

AiRuntime::AiRuntime(AiRuntimeDeps deps) : enabled_(deps.enabled), deps_(std::move(deps)) {
	if (deps_.db) {
		ai::ensure_budget_schema(*deps_.db);
		store_ = std::make_unique<org::Store>(std::move(*deps_.db), ai::budget_integer_columns());
		deps_.db.reset();
		budget_ = std::make_unique<ai::BudgetStore>(*store_, org::Clock{shared::now_ms, shared::random_uuid});
		work_budget_ = std::make_unique<ai::WorkBudget>(*budget_, deps_.models);
	}
	ai::Caller::Deps caller;
	caller.enabled = enabled_;
	caller.api_key = std::exchange(deps_.api_key, std::nullopt);
	caller.models = deps_.models;
	caller.fetch = deps_.fetch;
	caller.now_ms = shared::now_ms;
	caller.log = deps_.log;
	caller_ = std::make_unique<ai::Caller>(budget_.get(), std::move(caller));
	desk_ = std::make_unique<ai::CallerDesk>(*caller_, shared::now_ms);
	if (budget_ && (enabled_ || deps_.delegated)) periodic_ = std::make_unique<shared::Periodic>("ai budget", std::chrono::minutes(5), [this] { tick(); }, deps_.log, true);
}

std::string AiRuntime::describe() const {
	const auto reason = caller_->unavailable();
	if (!reason) return "AI calls on (organization API key, every call goes through the budget at /v1/admin/budgets)";
	return "AI calls off (" + std::string(*reason == "disabled" ? "CONCORDIA_AI is not 1" : *reason == "no_key" ? "CONCORDIA_ANTHROPIC_API_KEY is not set" : "no database for the budget") + ")";
}

void AiRuntime::start() {
	if (periodic_) periodic_->start();
}
void AiRuntime::stop() {
	desk_->stop();
	if (periodic_) periodic_->stop();
}

void AiRuntime::tick() {
	if (const auto expired = budget_->expire(); expired > 0 && deps_.log) deps_.log("ai: 精算できなかった予約 " + std::to_string(expired) + " 件を見積もり額で記録しました");
	for (const auto& text : budget_->due_notices()) {
		if (deps_.notify && !deps_.notify(text) && deps_.log) deps_.log("ai: 予算の知らせを送れませんでした");
	}
}

} // namespace concordia::app
