#include "harness/environment_policy.hpp"

#include <algorithm>
#include <array>

namespace concordia::harness {
namespace {
enum class Mode { remove, warn, keep };
struct Entry { std::string_view id; Mode hq; Mode cloud; };
constexpr std::array<Entry, 64> catalog{{
	{"outside-scope", Mode::remove, Mode::remove},
	{"max-repos", Mode::remove, Mode::remove},
	{"task-branch", Mode::remove, Mode::remove},
	{"branch-before-edit", Mode::warn, Mode::warn},
	{"code-acceptance-requirements", Mode::warn, Mode::warn},
	{"task-branch-live-required", Mode::warn, Mode::warn},
	{"submitted-task-boundary", Mode::keep, Mode::keep},
	{"task-main-origin", Mode::warn, Mode::warn},
	{"no-main-push", Mode::keep, Mode::keep},
	{"contract-incomplete", Mode::keep, Mode::keep},
	{"ddd-evidence", Mode::warn, Mode::warn},
	{"no-service-start-in-session", Mode::keep, Mode::warn},
	{"code-acceptance", Mode::keep, Mode::keep},
	{"no-op-test-in-worktree", Mode::keep, Mode::warn},
	{"task-branch-restored", Mode::warn, Mode::warn},
	{"strong-model-impl", Mode::warn, Mode::warn},
	{"gate-repository-unnamed_branch", Mode::warn, Mode::warn},
	{"conflux-flow-isolation", Mode::remove, Mode::remove},
	{"bash-reset-hard", Mode::keep, Mode::keep},
	{"vibes-file-limit", Mode::remove, Mode::remove},
	{"plan-unapproved", Mode::remove, Mode::remove},
	{"vibes-scope", Mode::remove, Mode::remove},
	{"gate-repository-git_timeout", Mode::remove, Mode::remove},
	{"main-push-allowlisted", Mode::keep, Mode::keep},
	{"bash-sqlite-copy", Mode::keep, Mode::keep},
	{"team-worktree-restriction", Mode::remove, Mode::remove},
	{"bash-backup-removal", Mode::keep, Mode::keep},
	{"bash-worktree-merge", Mode::keep, Mode::keep},
	{"inquiry-read-only", Mode::keep, Mode::keep},
	{"private-team-publication", Mode::keep, Mode::keep},
	{"use-case-read-only", Mode::keep, Mode::keep},
	{"custos-unity-required", Mode::keep, Mode::warn},
	{"Claude:no-cd-guard", Mode::keep, Mode::warn},
	{"Claude:harness-guard", Mode::keep, Mode::warn},
	{"Claude:github-pr-guard", Mode::keep, Mode::warn},
	{"Claude:harness-gate", Mode::keep, Mode::warn},
	{"Claude:concordia-hook", Mode::keep, Mode::keep},
	{"Claude:claude-code-prompt.mjs", Mode::keep, Mode::warn},
	{"Claude:anatomia-supply", Mode::keep, Mode::keep},
	{"Claude:harness-supply", Mode::keep, Mode::keep},
	{"Claude:harness-intent", Mode::keep, Mode::keep},
	{"Claude:discord-image-reminder", Mode::warn, Mode::warn},
	{"Claude:code-convention-check", Mode::keep, Mode::keep},
	{"Claude:cpp-convention-check", Mode::keep, Mode::keep},
	{"Claude:anatomia-verify", Mode::keep, Mode::keep},
	{"Claude:track-active-repo", Mode::keep, Mode::keep},
	{"Claude:window-title", Mode::keep, Mode::keep},
	{"Claude:reply-language-stop", Mode::keep, Mode::keep},
	{"Claude:reply-timezone-stop", Mode::keep, Mode::keep},
	{"Claude:cleanup-active-repo.sh", Mode::keep, Mode::keep},
	{"Claude:stop-concordia-agent.sh", Mode::keep, Mode::keep},
	{"Claude:Lictor.exe（ユーザー設定）", Mode::keep, Mode::keep},
	{"Codex:MCP Hook", Mode::keep, Mode::keep},
	{"Codex:codex-prompt.mjs", Mode::keep, Mode::keep},
	{"Codex:discord-image-reminder", Mode::keep, Mode::keep},
	{"Codex:PostToolUse event", Mode::keep, Mode::keep},
	{"Codex:codex-security-hook", Mode::keep, Mode::keep},
	{"Codex:concordia-hook", Mode::keep, Mode::keep},
	{"Git:pre-push", Mode::warn, Mode::keep},
	{"Git:post-checkout", Mode::warn, Mode::keep},
	{"Git:post-commit", Mode::warn, Mode::keep},
	{"Git:post-merge", Mode::warn, Mode::keep},
	{"Git:post-push", Mode::warn, Mode::keep},
	{"Git:check.sh", Mode::warn, Mode::keep},
}};
static_assert([] {
	for (auto a = catalog.begin(); a != catalog.end(); ++a) {
		if (a->id.empty()) return false;
		for (auto b = catalog.begin(); b != a; ++b)
			if (a->id == b->id) return false;
	}
	return true;
}());

constexpr Severity severity(Decision d) {
	if (d == Decision::allow) return Severity::info;
	if (d == Decision::warn) return Severity::warning;
	return Severity::error;
}
} // namespace

Result evaluate(const Context& c, std::span<const Hit> hits) {
	if (!c.assignment_verified || (c.environment != Environment::hq && c.environment != Environment::cloud))
		return {};
	Result out;
	out.observations_complete = c.checks_complete;
	Decision worst = Decision::allow;
	for (const auto& hit : hits) {
		const auto entry = std::find_if(catalog.begin(), catalog.end(), [&](const auto& e) { return e.id == hit.id; });
		if (entry == catalog.end() || (hit.origin != Origin::operational && hit.origin != Origin::protected_check)
			|| (hit.original != Decision::deny && hit.original != Decision::warn && hit.original != Decision::allow)) {
			out.observations_complete = false;
			continue; // retain other known observations
		}
		const Mode mode = c.environment == Environment::hq ? entry->hq : entry->cloud;
		Decision d = hit.original;
		if (hit.origin == Origin::operational) {
			if (mode == Mode::remove) continue;
			if (mode == Mode::warn && d == Decision::deny) d = Decision::warn;
		}
		worst = std::min(worst, d); // deny < warn < allow
		out.observations.push_back({entry->id, severity(d), Decision::deny});
	}
	// A missing guard observation must never look like an uneventful allow.
	if ((!c.authorized || !c.safeguards_passed) && worst != Decision::deny)
		out.observations_complete = false;
	if (c.authorized && c.safeguards_passed && out.observations_complete)
		out.decision = worst;
	for (auto& observation : out.observations) observation.decision = out.decision;
	return out;
}
} // namespace concordia::harness
