// Domain: runtime-orchestration
#include "app/thinking_runtime.hpp"

#include <utility>

namespace concordia::app {

ThinkingRuntime::ThinkingRuntime(lapilli::sqlite::Database db, org::Clock clock, thinking::Budget* budget, std::function<void(const std::string&)> log)
	: ledger_(std::move(db), {.clock = std::move(clock), .open = [this] { return open_ && open_(); }, .log = std::move(log), .budget = budget}) {}

void ThinkingRuntime::serve(std::function<bool()> open) { open_ = std::move(open); }

thinking::Answer ThinkingRuntime::carry(const std::string& worker, const std::string& body) {
	const auto params = lapilli::json::try_parse(body);
	if (!params) return {400, lapilli::Json{{"error", "invalid_body"}}};
	return ledger_.answer(worker, *params);
}

} // namespace concordia::app
