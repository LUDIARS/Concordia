// Domain: service-hub
#include "hub/display_state.hpp"

namespace concordia::hub {

const char* display_state_name(DisplayState state) noexcept {
	switch (state) {
	case DisplayState::ok: return "ok";
	case DisplayState::degraded: return "degraded";
	case DisplayState::blocked: return "blocked";
	case DisplayState::unknown: return "unknown";
	case DisplayState::unreachable: return "unreachable";
	case DisplayState::stale: return "stale";
	}
	return "unknown";
}

DisplayState decide_display_state(const std::optional<HubStatus>& read, std::int64_t now_ms, std::int64_t interval_ms) {
	if (!read) return DisplayState::unreachable;
	const std::int64_t age = now_ms - read->observed_at_ms;
	//時計のずれで未来の時刻が来たときも、間隔 1 回分を超えるものは信用しない
	if (age > 3 * interval_ms || -age > interval_ms) return DisplayState::stale;
	switch (read->state) {
	case ServiceState::ok: return DisplayState::ok;
	case ServiceState::degraded: return DisplayState::degraded;
	case ServiceState::blocked: return DisplayState::blocked;
	case ServiceState::unknown: return DisplayState::unknown;
	}
	return DisplayState::unknown;
}

bool is_current(DisplayState state) noexcept {
	return state != DisplayState::unreachable && state != DisplayState::stale;
}

} // namespace concordia::hub
