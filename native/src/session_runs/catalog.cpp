// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版) / 9. 人の口 (管理トークン)
#include "session_runs/catalog.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace concordia::session_runs {

namespace body = nexus::body;

namespace {

constexpr std::size_t kMaxWorkflow = 64 * 1024;
constexpr std::size_t kMaxOperations = 50;
constexpr std::size_t kMaxNames = 50;
constexpr std::int64_t kMaxRepositoryBytes = 50'000'000;	//委託条件 1
constexpr std::int64_t kMaxRunSeconds = 6 * 60 * 60;
constexpr const char* kExecutable = "executableSha256";

bool contains(const std::vector<std::string>& list, const std::string& value) { return std::find(list.begin(), list.end(), value) != list.end(); }

std::int64_t positive(const Json& object, const std::string& path, const char* key, std::int64_t max) {
	const auto value = body::count(object, path, key, max);
	if (value == 0) body::fail(path + "." + key + ": must be at least 1");
	return value;
}

//クラウドへ出してよい仕事か (cloud-work-eligibility.md)。撮影は、負荷 (条件 3) と LLM の指示 (条件 4) を求めない
void check_eligibility(const Json& operation, const std::string& parent) {
	const auto& value = fields::object(operation, parent, "eligibility");
	const auto path = parent + ".eligibility";
	body::strict(value, path, {"repositoryBytes", "standardEnvironment", "largeDependencyClone", "heavyWork", "needsLlm", "capture"});
	if (positive(value, path, "repositoryBytes", 1'000'000'000'000) > kMaxRepositoryBytes) body::fail(path + ".repositoryBytes: over 50 MB");
	if (!body::boolean(value, path, "standardEnvironment")) body::fail(path + ".standardEnvironment: must be true");
	if (body::boolean(value, path, "largeDependencyClone")) body::fail(path + ".largeDependencyClone: must be false");
	const bool heavy = body::boolean(value, path, "heavyWork");
	const bool llm = body::boolean(value, path, "needsLlm");
	if (!body::boolean(value, path, "capture") && !(heavy && llm)) body::fail(path + ": only a capture may be light or run without an LLM");
}

std::vector<std::string> names(const Json& object, const std::string& path, const char* key) {
	auto out = fields::tokens(object, path, key, kMaxNames, 64);
	if (out.empty()) body::fail(path + "." + key + ": must not be empty");
	return out;
}

Operation read_operation(const Json& value, const std::string& path) {
	body::strict(value, path,
		{"service", "operation", "kind", "profiles", "targets", "inputKeys", "textKeys", "requires", "timeLimitSec", "cleanupSec", "automatic", "effects", "eligibility"});
	Operation out;
	out.service = body::token(value, path, "service", 64);
	out.operation = body::token(value, path, "operation", 64);
	const auto kind = parse_kind(body::one_of(value, path, "kind", {"one-shot", "service"}));
	if (!kind) body::fail(path + ".kind: unexpected value");
	out.kind = *kind;
	out.profiles = names(value, path, "profiles");
	out.targets = names(value, path, "targets");
	out.input_keys = fields::tokens(value, path, "inputKeys", kMaxNames, 64);
	if (value.contains("textKeys")) out.text_keys = fields::tokens(value, path, "textKeys", kMaxNames, 64);
	for (const auto& key : out.text_keys) {
		if (!contains(out.input_keys, key)) body::fail(path + ".textKeys: only names of inputKeys");
	}
	out.requirements = fields::text_map(value, path, "requires", kMaxNames);
	(void)fields::sha256(fields::object(value, path, "requires"), path + ".requires", kExecutable);
	const auto limit = positive(value, path, "timeLimitSec", kMaxRunSeconds);
	const auto cleanup = positive(value, path, "cleanupSec", kMaxRunSeconds);
	if (limit + cleanup > kMaxRunSeconds) body::fail(path + ".timeLimitSec: with cleanupSec at most 6 hours");
	out.time_limit_ms = limit * 1000;
	out.cleanup_ms = cleanup * 1000;
	out.automatic = body::boolean(value, path, "automatic");
	const auto effects = fields::tokens(value, path, "effects", 5, 40);
	for (const auto& effect : effects) {
		if (!contains({"payment", "publish", "merge", "production-change", "delete"}, effect)) body::fail(path + ".effects: unexpected value");
	}
	if (out.automatic && !effects.empty()) body::fail(path + ".automatic: a person decides operations with effects");
	//証拠が無くても、クラウドでない起動先へは出せる
	if (value.contains("eligibility")) {
		check_eligibility(value, path);
		out.cloud_eligible = true;
	}
	return out;
}

Workflow read_workflow(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "id", "name", "version", "definitionHash", "contract", "ownerWork", "operations", "limits"});
	body::schema_version(root, top);
	Workflow out;
	out.id = body::token(root, top, "id", 64);
	out.name = body::text(root, top, "name", 1, 200);
	out.version = body::token(root, top, "version", 64);
	out.definition_hash = fields::sha256(root, top, "definitionHash");
	(void)body::one_of(root, top, "contract", {"personal"});
	if (!body::boolean(root, top, "ownerWork")) body::fail("body.ownerWork: the personal contract runs only the owner's own work");
	const auto& rows = body::array(root, top, "operations", kMaxOperations);
	if (rows.empty()) body::fail("body.operations: must not be empty");
	std::set<std::pair<std::string, std::string>> seen;
	for (std::size_t i = 0; i < rows.size(); ++i) {
		const auto path = "body.operations[" + std::to_string(i) + "]";
		auto operation = read_operation(rows[i], path);
		if (!seen.emplace(operation.service, operation.operation).second) body::fail(path + ".operation: duplicated");
		out.operations.push_back(std::move(operation));
	}
	const auto& limits = fields::object(root, top, "limits");
	body::strict(limits, "body.limits", {"maxConcurrent", "maxPerDay", "maxConsecutiveFailures"});
	out.limits = {positive(limits, "body.limits", "maxConcurrent", 20), positive(limits, "body.limits", "maxPerDay", 1000), positive(limits, "body.limits", "maxConsecutiveFailures", 100)};
	return out;
}

TargetForm read_target(const Json& root) {
	const std::string top = "body";
	body::strict(root, top, {"schemaVersion", "id", "provider", "environmentId", "launcherSite", "relayWorker"});
	body::schema_version(root, top);
	//ほかの提供元は、規約と鍵の渡し方を確かめるまで足さない
	const auto provider = parse_provider(body::one_of(root, top, "provider", {"claude-cloud", "worker"}));
	if (!provider) body::fail("body.provider: unexpected value");
	auto relay = body::optional_token(root, top, "relayWorker", 200);
	if (relay && *provider == Provider::Worker) body::fail("body.relayWorker: only with claude-cloud");
	return {body::token(root, top, "id", 64), *provider, body::token(root, top, "environmentId", 200), body::token(root, top, "launcherSite", 200), std::move(relay)};
}

} // namespace

std::string_view name_of(Provider value) { return value == Provider::Worker ? "worker" : "claude-cloud"; }
std::optional<Provider> parse_provider(std::string_view text) {
	for (const auto each : {Provider::ClaudeCloud, Provider::Worker}) {
		if (name_of(each) == text) return each;
	}
	return std::nullopt;
}

std::string_view name_of(Denial value) {
	switch (value) {
	case Denial::NotOwnerRequest: return "not_owner_request";
	case Denial::WorkflowNotRegistered: return "workflow_not_registered";
	case Denial::WorkflowDisabled: return "workflow_disabled";
	case Denial::WorkflowVersionMismatch: return "workflow_version_mismatch";
	case Denial::WorkflowDefinitionMismatch: return "workflow_definition_mismatch";
	case Denial::StoppedAfterFailures: return "stopped_after_failures";
	case Denial::OperationOutOfScope: return "operation_out_of_scope";
	case Denial::NeedsHumanDecision: return "needs_human_decision";
	case Denial::ProfileOutOfScope: return "profile_out_of_scope";
	case Denial::TargetOutOfScope: return "target_out_of_scope";
	case Denial::InputOutOfScope: return "input_out_of_scope";
	case Denial::TargetNotRegistered: return "target_not_registered";
	case Denial::TargetNotVerified: return "target_not_verified";
	case Denial::NotCloudEligible: return "not_cloud_eligible";
	case Denial::UsageLimit: return "usage_limit";
	case Denial::SameRequestActive: return "same_request_active";
	case Denial::SameRequestUnknown: return "same_request_unknown";
	case Denial::ConcurrencyLimit: return "concurrency_limit";
	case Denial::DailyLimit: return "daily_limit";
	}
	return "workflow_not_registered";
}

const Operation* Workflow::find(std::string_view service, std::string_view operation) const {
	for (const auto& each : operations) {
		if (each.service == service && each.operation == operation) return &each;
	}
	return nullptr;
}

std::optional<Denial> scope_denial(const Submission& submission, const Workflow* current, const WorkflowState& state) {
	if (!submission.owner_request) return Denial::NotOwnerRequest;
	if (!current) return Denial::WorkflowNotRegistered;
	if (!state.enabled) return Denial::WorkflowDisabled;
	if (submission.workflow_version != current->version) return Denial::WorkflowVersionMismatch;
	if (submission.definition_hash != current->definition_hash) return Denial::WorkflowDefinitionMismatch;
	if (state.failures >= current->limits.max_consecutive_failures) return Denial::StoppedAfterFailures;
	const auto* operation = current->find(submission.service, submission.operation);
	if (!operation) return Denial::OperationOutOfScope;
	if (!operation->automatic) return Denial::NeedsHumanDecision;
	if (!contains(operation->profiles, submission.profile)) return Denial::ProfileOutOfScope;
	if (!contains(operation->targets, submission.target)) return Denial::TargetOutOfScope;
	const bool known = std::all_of(submission.input.begin(), submission.input.end(), [&](const auto& item) {
		if (!contains(operation->input_keys, item.first)) return false;
		return !item.second.is_string() || item.second.template get_ref<const std::string&>().size() <= kMaxInputText || contains(operation->text_keys, item.first);
	});
	return known ? std::nullopt : std::optional(Denial::InputOutOfScope);
}

std::optional<Denial> target_denial(const std::optional<TargetState>& target, const Operation* operation) {
	if (!target) return Denial::TargetNotRegistered;
	if (target->provider == Provider::ClaudeCloud && operation && !operation->cloud_eligible) return Denial::NotCloudEligible;
	if (!target->verified) return Denial::TargetNotVerified;
	if (target->blocked) return Denial::UsageLimit;
	return std::nullopt;
}

nexus::Parsed<Workflow> parse_workflow(std::string_view text) { return fields::parse_with<Workflow>(text, kMaxWorkflow, read_workflow); }
nexus::Parsed<TargetForm> parse_target(std::string_view text) { return fields::parse_with<TargetForm>(text, kMaxWorkflow, read_target); }

} // namespace concordia::session_runs
