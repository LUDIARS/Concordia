// Domain: chat-platforms
// 審査の掲示の同期 1 回分 (P7i)。説明は test_forum_sync.hpp。
#include "notify/test_forum_sync.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace concordia::notify {

std::int64_t read_test_forum_reconcile_sec(const std::optional<std::string>& raw) {
	if (!raw || lapilli::text::js_trim(*raw).empty()) return kTestForumReconcileSecDefault;
	const double value = lapilli::js_math::js_to_number(*raw);
	if (!std::isfinite(value)) throw std::invalid_argument("CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC must be a number");
	if (value <= 0) return 0;
	return std::max<std::int64_t>(kTestForumReconcileSecMin, static_cast<std::int64_t>(std::floor(value)));
}

TestForumReconcileResult run_test_forum_sync(const TestForumSyncDeps& deps, const std::string& reason) {
	const auto now = deps.now_ms ? deps.now_ms : std::function<std::int64_t()>(shared::now_ms);
	const auto started_at = now();
	//掲載の対象は Test OK に限らず open な local PR 全件 (登録・審査の時点で載せる)
	const auto open = deps.source.list_open();
	std::vector<TestForumTerminal> terminals;
	try {
		for (const auto& pr : deps.source.list_terminal()) terminals.push_back(terminal_of(pr));
	} catch (const std::exception&) {
		if (deps.warn) deps.warn("test-forum " + reason + " terminal PR lookup failed; continuing without terminal status");
		terminals.clear();
	}
	const auto terminal_count = terminals.size();
	TestForumReconcileInput input;
	input.candidates = build_test_forum_candidates(open);
	input.terminals = std::move(terminals);
	input.terminal_detail = deps.source.detail;
	input.surfaces = deps.surfaces;
	input.adapter = deps.adapter;
	input.warn = deps.warn;
	const auto result = reconcile_test_forum(std::move(input));
	if (deps.info) {
		deps.info("test-forum " + reason + " reconcile: scanned=" + std::to_string(result.scanned) + " kept=" + std::to_string(result.kept) +
			" updated=" + std::to_string(result.updated) + " created=" + std::to_string(result.created) + " closed=" + std::to_string(result.closed) +
			" failed=" + std::to_string(result.failed) + " open=" + std::to_string(open.size()) + " terminal=" + std::to_string(terminal_count) +
			" changed=" + std::to_string(result.updated + result.created + result.closed) + " durationMs=" + std::to_string(now() - started_at));
	}
	return result;
}

} // namespace concordia::notify
