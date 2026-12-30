// Domain: configuration
#include "config/mode.hpp"

#include <algorithm>

namespace concordia::config {

const char* mode_name(Mode mode) noexcept {
	return mode == Mode::org ? "org" : "solo";
}

const char* mode_error_code_name(ModeErrorCode code) noexcept {
	switch (code) {
	case ModeErrorCode::mode_missing: return "mode_missing";
	case ModeErrorCode::mode_invalid: return "mode_invalid";
	case ModeErrorCode::gen5_mode_mismatch: return "gen5_mode_mismatch";
	case ModeErrorCode::solo_org_env: return "solo_org_env";
	case ModeErrorCode::solo_owner_missing: return "solo_owner_missing";
	}
	return "unknown";
}

const std::vector<std::string>& org_only_env_prefixes() {
	static const std::vector<std::string> prefixes{
		"CONCORDIA_FEDERATION_",
		"CONCORDIA_TRUSTED_INPUT_",
		"CONCORDIA_SUBSIDIARY_",
		"CONCORDIA_DISCORD_SUBSIDIARY_",
		"CONCORDIA_CONSULT_",
	};
	return prefixes;
}

namespace {

std::optional<Mode> parse_mode(const std::string& value) {
	if (value == "solo") return Mode::solo;
	if (value == "org") return Mode::org;
	return std::nullopt;
}

} // namespace

ModeDecision resolve_mode(const Env& env) {
	const auto raw = env.get("CONCORDIA_MODE");
	if (!raw) {
		throw ModeError(ModeErrorCode::mode_missing, "CONCORDIA_MODE must be set to solo or org (no default)");
	}
	const auto mode = parse_mode(*raw);
	if (!mode) {
		throw ModeError(ModeErrorCode::mode_invalid, "CONCORDIA_MODE must be solo or org (got '" + *raw + "')");
	}
	if (const auto gen5 = env.get("CONCORDIA_GEN5_MODE"); gen5 && *gen5 != *raw) {
		throw ModeError(ModeErrorCode::gen5_mode_mismatch,
			"CONCORDIA_GEN5_MODE must equal CONCORDIA_MODE (" + *raw + "), got '" + *gen5 + "'");
	}
	ModeDecision decision;
	decision.mode = *mode;
	if (*mode == Mode::org) return decision;

	//solo: 組織の機能の env があれば拒む (名前だけ出し、値は出さない)
	std::vector<std::string> found;
	for (const auto& name : env.names()) {
		for (const auto& prefix : org_only_env_prefixes()) {
			if (name.rfind(prefix, 0) == 0) {
				found.push_back(name);
				break;
			}
		}
	}
	if (!found.empty()) {
		std::sort(found.begin(), found.end());
		std::string list;
		for (const auto& name : found) {
			if (!list.empty()) list += ", ";
			list += name;
		}
		throw ModeError(ModeErrorCode::solo_org_env, "solo mode refuses org-only settings: " + list);
	}
	const auto owner = env.get("CONCORDIA_OWNER_CR_USER_ID");
	if (!owner) {
		throw ModeError(ModeErrorCode::solo_owner_missing, "solo mode needs CONCORDIA_OWNER_CR_USER_ID");
	}
	decision.owner_cernere_user_id = *owner;
	return decision;
}

} // namespace concordia::config
