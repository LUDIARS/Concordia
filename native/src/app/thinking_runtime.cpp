// Domain: runtime-orchestration
// @implements SPEC-CC-DELEGATED-THINKING-RELAY
#include "app/thinking_runtime.hpp"

#include <algorithm>
#include <utility>

namespace concordia::app {

ThinkingRuntime::ThinkingRuntime(lapilli::sqlite::Database db, org::Clock clock, thinking::Budget* budget, std::function<void(const std::string&)> log)
	: ledger_(std::move(db), {.clock = std::move(clock), .open = [this] {
		if (!tokens_) return false;
		const auto workers = tokens_();
		return std::ranges::any_of(workers, [](const auto& worker) { return worker.at("thinking") == true; });
	}, .log = std::move(log), .budget = budget}) {}

void ThinkingRuntime::serve(std::function<lapilli::Json()> tokens) { tokens_ = std::move(tokens); }

session_runs::CallAnswer ThinkingRuntime::carry(const std::string& worker, const std::string& body) {
	const auto params = lapilli::json::try_parse(body);
	if (!params) return session_runs::error_answer(400, "invalid_body");
	auto said = ledger_.answer(worker, *params);
	return {said.status, std::move(said.body)};
}

} // namespace concordia::app
