// Domain: http-interface
#include "interfaces/slow_operations.hpp"

#include <algorithm>
#include <array>

namespace concordia::interfaces {

namespace {

constexpr std::int64_t kMinute = 60'000;

//期限は、外の呼び出し 1 回ずつの上限を足した長さ。サービスの API の定義 (spec/interface/) の timeoutMs と同じ
constexpr std::array<SlowOperation, 15> kOperations{{
	{0x1001, "confirms-start", "POST", "/v1/confirm/start", 150 * kMinute},
	{0x1002, "confirms-ok", "POST", "/v1/confirm/ok", 90 * kMinute},
	{0x1003, "confirms-ng", "POST", "/v1/confirm/ng", 50 * kMinute},
	{0x1010, "prs-submit", "POST", "/v1/prs/local/direct", 2 * kMinute, false},
	{0x1011, "prs-merge", "POST", "/v1/prs/local/:id/merge", 4 * kMinute},
	{0x1020, "issues-approve", "POST", "/v1/github/issue-runs/:id/approve", 5 * kMinute},
	{0x1021, "issues-retry", "POST", "/v1/github/issue-runs/:id/retry", 15 * kMinute},
	{0x1030, "teams-assign-role", "POST", "/v1/teams/:id/role-assignments", 15 * kMinute},
	{0x1031, "teams-assign-role-by-tag", "POST", "/v1/teams/:id/role-assignments/by-tag", 30 * kMinute},
	{0x1032, "teams-post-card", "POST", "/v1/teams/:id/cards", 2 * kMinute, false},
	{0x1040, "projects-register", "POST", "/v1/project-codes", kMinute},
	{0x1041, "projects-add-revisor-test", "POST", "/v1/project-codes/:code/revisor-tests", kMinute},
	{0x1050, "bounty-judge", "POST", "/v1/admin/bounty/reports/:id/judgement", 2 * kMinute},
	{0x1051, "bounty-decide-appeal", "POST", "/v1/admin/bounty/reports/:id/appeal-decision", 2 * kMinute},
	{0x1052, "bounty-retry-task", "POST", "/v1/admin/bounty/reports/:id/retry-task", 2 * kMinute},
}};

std::string_view take_segment(std::string_view& rest) {
	const auto slash = rest.find('/');
	const auto segment = rest.substr(0, slash);
	rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
	return segment;
}

bool matches(std::string_view pattern, std::string_view path) {
	if (std::ranges::count(pattern, '/') != std::ranges::count(path, '/')) return false;
	while (!pattern.empty()) {
		const auto wanted = take_segment(pattern);
		const auto got = take_segment(path);
		if (wanted.starts_with(':') ? got.empty() : wanted != got) return false;
	}
	return true;
}

} // namespace

std::span<const SlowOperation> slow_operations() { return kOperations; }

const SlowOperation* find_slow_operation(std::string_view method, std::string_view path) {
	const auto* const found = std::ranges::find_if(kOperations, [&](const SlowOperation& each) { return method == each.method && matches(each.path, path); });
	return found == kOperations.end() ? nullptr : &*found;
}

} // namespace concordia::interfaces
