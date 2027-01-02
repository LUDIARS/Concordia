#include "harness/environment_policy.hpp"
#include <lapilli/test/check.hpp>

#include <array>

using namespace concordia::harness;
namespace {
constexpr Context hq{Environment::hq, true, true, true, true};
constexpr Context cloud{Environment::cloud, true, true, true, true};
constexpr auto op = Origin::operational;
constexpr auto guard = Origin::protected_check;

void check_rule(std::string_view id, Decision local, Decision remote) {
	for (auto c : {hq, cloud}) {
		const auto expected = c.environment == Environment::hq ? local : remote;
		for (auto d : {Decision::deny, Decision::warn, Decision::allow}) {
			const auto result = evaluate(c, std::array{Hit{id, d, op}});
			LAPILLI_CHECK(result.observations_complete);
			const bool removed = expected == Decision::allow;
			LAPILLI_CHECK(result.decision == (removed || d == Decision::allow ? Decision::allow :
				(d == Decision::warn ? Decision::warn : expected)));
			LAPILLI_CHECK(result.observations.size() == (removed ? 0U : 1U));
			if (!removed) {
				LAPILLI_CHECK(result.observations.front().rule_id == id);
				LAPILLI_CHECK(result.observations.front().decision == result.decision);
			}
		}
		const auto hard = evaluate(c, std::array{Hit{id, Decision::deny, guard}});
		LAPILLI_CHECK(hard.decision == Decision::deny && hard.observations.size() == 1);
		for (int missing = 0; missing < 4; ++missing) {
			auto partial = c;
			std::array fields{&partial.assignment_verified, &partial.authorized, &partial.checks_complete, &partial.safeguards_passed};
			*fields[missing] = false;
			LAPILLI_CHECK(evaluate(partial, std::array{Hit{id, Decision::deny, op}}).decision == Decision::deny);
		}
	}
}
} // namespace

LAPILLI_TEST("outside-scope") { check_rule("outside-scope", Decision::allow, Decision::allow); }
LAPILLI_TEST("max-repos") { check_rule("max-repos", Decision::allow, Decision::allow); }
LAPILLI_TEST("task-branch") { check_rule("task-branch", Decision::allow, Decision::allow); }
LAPILLI_TEST("branch-before-edit") { check_rule("branch-before-edit", Decision::warn, Decision::warn); }
LAPILLI_TEST("code-acceptance-requirements") { check_rule("code-acceptance-requirements", Decision::warn, Decision::warn); }
LAPILLI_TEST("task-branch-live-required") { check_rule("task-branch-live-required", Decision::warn, Decision::warn); }
LAPILLI_TEST("submitted-task-boundary") { check_rule("submitted-task-boundary", Decision::deny, Decision::deny); }
LAPILLI_TEST("task-main-origin") { check_rule("task-main-origin", Decision::warn, Decision::warn); }
LAPILLI_TEST("no-main-push") { check_rule("no-main-push", Decision::deny, Decision::deny); }
LAPILLI_TEST("contract-incomplete") { check_rule("contract-incomplete", Decision::deny, Decision::deny); }
LAPILLI_TEST("ddd-evidence") { check_rule("ddd-evidence", Decision::warn, Decision::warn); }
LAPILLI_TEST("no-service-start-in-session") { check_rule("no-service-start-in-session", Decision::deny, Decision::warn); }
LAPILLI_TEST("code-acceptance") { check_rule("code-acceptance", Decision::deny, Decision::deny); }
LAPILLI_TEST("no-op-test-in-worktree") { check_rule("no-op-test-in-worktree", Decision::deny, Decision::warn); }
LAPILLI_TEST("task-branch-restored") { check_rule("task-branch-restored", Decision::warn, Decision::warn); }
LAPILLI_TEST("strong-model-impl") { check_rule("strong-model-impl", Decision::warn, Decision::warn); }
LAPILLI_TEST("gate-repository-unnamed_branch") { check_rule("gate-repository-unnamed_branch", Decision::warn, Decision::warn); }
LAPILLI_TEST("conflux-flow-isolation") { check_rule("conflux-flow-isolation", Decision::allow, Decision::allow); }
LAPILLI_TEST("bash-reset-hard") { check_rule("bash-reset-hard", Decision::deny, Decision::deny); }
LAPILLI_TEST("vibes-file-limit") { check_rule("vibes-file-limit", Decision::allow, Decision::allow); }
LAPILLI_TEST("plan-unapproved") { check_rule("plan-unapproved", Decision::allow, Decision::allow); }
LAPILLI_TEST("vibes-scope") { check_rule("vibes-scope", Decision::allow, Decision::allow); }
LAPILLI_TEST("gate-repository-git_timeout") { check_rule("gate-repository-git_timeout", Decision::allow, Decision::allow); }
LAPILLI_TEST("main-push-allowlisted") { check_rule("main-push-allowlisted", Decision::deny, Decision::deny); }
LAPILLI_TEST("bash-sqlite-copy") { check_rule("bash-sqlite-copy", Decision::deny, Decision::deny); }
LAPILLI_TEST("team-worktree-restriction") { check_rule("team-worktree-restriction", Decision::allow, Decision::allow); }
LAPILLI_TEST("bash-backup-removal") { check_rule("bash-backup-removal", Decision::deny, Decision::deny); }
LAPILLI_TEST("bash-worktree-merge") { check_rule("bash-worktree-merge", Decision::deny, Decision::deny); }
LAPILLI_TEST("inquiry-read-only") { check_rule("inquiry-read-only", Decision::deny, Decision::deny); }
LAPILLI_TEST("private-team-publication") { check_rule("private-team-publication", Decision::deny, Decision::deny); }
LAPILLI_TEST("use-case-read-only") { check_rule("use-case-read-only", Decision::deny, Decision::deny); }
LAPILLI_TEST("custos-unity-required") { check_rule("custos-unity-required", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:no-cd-guard") { check_rule("Claude:no-cd-guard", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:harness-guard") { check_rule("Claude:harness-guard", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:github-pr-guard") { check_rule("Claude:github-pr-guard", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:harness-gate") { check_rule("Claude:harness-gate", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:concordia-hook") { check_rule("Claude:concordia-hook", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:claude-code-prompt.mjs") { check_rule("Claude:claude-code-prompt.mjs", Decision::deny, Decision::warn); }
LAPILLI_TEST("Claude:anatomia-supply") { check_rule("Claude:anatomia-supply", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:harness-supply") { check_rule("Claude:harness-supply", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:harness-intent") { check_rule("Claude:harness-intent", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:discord-image-reminder") { check_rule("Claude:discord-image-reminder", Decision::warn, Decision::warn); }
LAPILLI_TEST("Claude:code-convention-check") { check_rule("Claude:code-convention-check", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:cpp-convention-check") { check_rule("Claude:cpp-convention-check", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:anatomia-verify") { check_rule("Claude:anatomia-verify", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:track-active-repo") { check_rule("Claude:track-active-repo", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:window-title") { check_rule("Claude:window-title", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:reply-language-stop") { check_rule("Claude:reply-language-stop", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:reply-timezone-stop") { check_rule("Claude:reply-timezone-stop", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:cleanup-active-repo.sh") { check_rule("Claude:cleanup-active-repo.sh", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:stop-concordia-agent.sh") { check_rule("Claude:stop-concordia-agent.sh", Decision::deny, Decision::deny); }
LAPILLI_TEST("Claude:Lictor.exe（ユーザー設定）") { check_rule("Claude:Lictor.exe（ユーザー設定）", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:MCP Hook") { check_rule("Codex:MCP Hook", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:codex-prompt.mjs") { check_rule("Codex:codex-prompt.mjs", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:discord-image-reminder") { check_rule("Codex:discord-image-reminder", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:PostToolUse event") { check_rule("Codex:PostToolUse event", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:codex-security-hook") { check_rule("Codex:codex-security-hook", Decision::deny, Decision::deny); }
LAPILLI_TEST("Codex:concordia-hook") { check_rule("Codex:concordia-hook", Decision::deny, Decision::deny); }
LAPILLI_TEST("Git:pre-push") { check_rule("Git:pre-push", Decision::warn, Decision::deny); }
LAPILLI_TEST("Git:post-checkout") { check_rule("Git:post-checkout", Decision::warn, Decision::deny); }
LAPILLI_TEST("Git:post-commit") { check_rule("Git:post-commit", Decision::warn, Decision::deny); }
LAPILLI_TEST("Git:post-merge") { check_rule("Git:post-merge", Decision::warn, Decision::deny); }
LAPILLI_TEST("Git:post-push") { check_rule("Git:post-push", Decision::warn, Decision::deny); }
LAPILLI_TEST("Git:check.sh") { check_rule("Git:check.sh", Decision::warn, Decision::deny); }

LAPILLI_TEST("nested guards survive wrapper warnings in either order") {
	for (auto wrapper : {"Claude:harness-guard", "Claude:github-pr-guard", "Claude:harness-gate", "Git:pre-push"}) {
		auto context = std::string_view(wrapper) == "Git:pre-push" ? hq : cloud;
		for (auto inner : {"no-main-push", "submitted-task-boundary", "bash-reset-hard", "private-team-publication", "code-acceptance"}) {
			std::array hits{Hit{wrapper, Decision::deny, op}, Hit{inner, Decision::deny, guard}};
			for (int i = 0; i != 2; ++i) {
				auto result = evaluate(context, hits);
				LAPILLI_CHECK(result.decision == Decision::deny && result.observations.size() == 2);
				LAPILLI_CHECK(result.observations[i].severity == Severity::warning);
				LAPILLI_CHECK(result.observations[1-i].severity == Severity::error);
				for (const auto& row : result.observations) LAPILLI_CHECK(row.decision == Decision::deny);
				std::swap(hits[0], hits[1]);
			}
		}
	}
}

LAPILLI_TEST("missing context and unknown input cannot authorize or leak raw text") {
	LAPILLI_CHECK(evaluate({}, {}).decision == Decision::deny);
	auto c = cloud;
	c.environment = Environment::unknown;
	LAPILLI_CHECK(evaluate(c, {}).decision == Decision::deny);
	for (auto bad : {Hit{"unregistered text", Decision::deny, op}, Hit{"task-branch", Decision::deny, Origin::unknown},
		Hit{"task-branch", static_cast<Decision>(99), op}}) {
		const auto result = evaluate(cloud, std::array{bad, Hit{"task-branch-live-required", Decision::deny, op}});
		LAPILLI_CHECK(!result.observations_complete && result.decision == Decision::deny);
		LAPILLI_CHECK(result.observations.size() == 1 && result.observations.front().severity == Severity::warning);
	}
}
