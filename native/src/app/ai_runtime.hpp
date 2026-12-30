// Domain: runtime-orchestration
// Cc 自身の AI の口と予算の組み立て (計画の決定 71)。予算の DB・呼び出しの口・期限切れの片づけ・上限に近づいた知らせを持つ。
// 機能は desk() に「考える仕事」を頼む。caller() を直接使うのは Web の会話だけ。鍵か DB が無くても作れて、そのときの呼び出しは理由付きで断られる。
#pragma once
#include "ai/caller.hpp"
#include "ai/desk.hpp"
#include "ai/work_budget.hpp"
#include "http/ai_budget_routes.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct AiRuntimeDeps {
	bool enabled = false;	//CONCORDIA_AI=1
	bool delegated = false;	//CONCORDIA_DELEGATED_THINKING=1。委託する仕事の費用も、同じ予算で見る
	std::optional<lapilli::sqlite::Database> db;	//無ければ予算を持てないので AI は動かない
	std::optional<std::string> api_key;
	std::map<std::string, std::string> models = ai::default_models();
	ai::Caller::Fetch fetch;
	std::function<bool(const std::string&)> notify;	//管制のチャンネルへ。無ければ画面だけ
	std::function<void(const std::string&)> log;
};

class AiRuntime {
public:
	explicit AiRuntime(AiRuntimeDeps deps);
	~AiRuntime() { stop(); }

	[[nodiscard]] ai::Caller& caller() { return *caller_; }
	[[nodiscard]] thinking::Desk& desk() { return *desk_; }
	//委託する仕事の費用を見る口。予算を持てなければ nullptr
	[[nodiscard]] thinking::Budget* work_budget() { return work_budget_.get(); }
	[[nodiscard]] http::AiBudgetRouteDeps routes() { return {budget_.get(), enabled_ || deps_.delegated}; }
	[[nodiscard]] std::string describe() const;
	void start();
	void stop();

private:
	void tick();

	bool enabled_;
	AiRuntimeDeps deps_;
	std::unique_ptr<org::Store> store_;
	std::unique_ptr<ai::BudgetStore> budget_;
	std::unique_ptr<ai::WorkBudget> work_budget_;
	std::unique_ptr<ai::Caller> caller_;
	std::unique_ptr<ai::CallerDesk> desk_;
	std::unique_ptr<shared::Periodic> periodic_;
};

} // namespace concordia::app
