#pragma once
#include "ana/engine/engine.hpp"

namespace concordia::ana::connect {

// All fields except chain are from the host's verified principal and fixed project.
// v1 accepts one opaque event ID per root call. No user text or financial data in ANA.
struct Caller {
	std::string tenant, project, service, actor, chain;
};

struct SkillPlan {
	FlowDefinition flow;
	EventPin pin;
	std::string provider, trigger, revision;
};

// The host supplies its own grant independently of the proposed flow and manifest.
struct Grant {
	std::string data;
	std::optional<std::string> route;
};

// Manifest is a reviewed, local capability lock, never supplied by the caller.
Checked<SkillPlan> compile_skills(const Json& manifest, const Json& definition, const ServiceRegistry& services,
	const Engine& engine, const std::string& project, const Grant& grant);
std::expected<Started, StartFailure> execute(Engine& engine, const SkillPlan& plan, const Caller& caller, std::string_view trigger);
std::expected<Json, std::string> read_chain(LedgerStore& store, const Caller& caller, std::int64_t after_seq = 0);

} // namespace concordia::ana::connect
