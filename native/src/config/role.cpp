// Domain: configuration
#include "config/role.hpp"

#include <stdexcept>

namespace concordia::config {

const char* role_name(Role role) noexcept {
	switch (role) {
	case Role::single: return "single";
	case Role::control: return "control";
	case Role::worker: return "worker";
	}
	return "single";
}

Role read_role(const Env& env) {
	const auto value = env.get("CONCORDIA_ROLE");
	if (!value) return Role::single;
	for (const auto each : {Role::single, Role::control, Role::worker}) {
		if (*value == role_name(each)) return each;
	}
	throw std::invalid_argument("CONCORDIA_ROLE must be single, control or worker");
}

} // namespace concordia::config
