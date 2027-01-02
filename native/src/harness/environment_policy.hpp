#pragma once

#include <span>
#include <string_view>
#include <vector>

namespace concordia::harness {
enum class Environment { unknown, hq, cloud };
enum class Decision { deny, warn, allow };
enum class Severity { error, warning, info };
enum class Origin { unknown, operational, protected_check };

// In-process evidence from the authoritative evaluator only. Never deserialize from hook input.
struct Context {
	Environment environment = Environment::unknown;
	bool assignment_verified = false; // includes policy version and target identity
	bool authorized = false; // current scoped grant, approval and revocation checked
	bool checks_complete = false; // includes inner hook results
	bool safeguards_passed = false; // independent of the operational policy
};
struct Hit {
	std::string_view id;
	Decision original = Decision::deny;
	Origin origin = Origin::unknown;
};
struct Observation {
	std::string_view rule_id; // static catalog storage only
	Severity severity;
	Decision decision; // whole evaluation
};
struct Result {
	Decision decision = Decision::deny;
	bool observations_complete = false;
	std::vector<Observation> observations;
};

[[nodiscard]] Result evaluate(const Context& context, std::span<const Hit> hits);
} // namespace concordia::harness
