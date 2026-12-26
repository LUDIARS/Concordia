// Domain: service-hub
// Cc の表示の状態 (受入条件 2)
#include "hub/display_state.hpp"
#include "hub_fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::hub;

namespace {

HubStatus status(ServiceState state = ServiceState::ok) {
	HubStatus s = std::get<HubStatus>(validate_hub_status(concordia::test::sample_status()));
	s.state = state;
	return s;
}

constexpr std::int64_t kInterval = 60'000;
constexpr std::int64_t kAt = concordia::test::kObservedMs;

} // namespace

LAPILLI_TEST("届かなければ unreachable") {
	LAPILLI_CHECK(decide_display_state(std::nullopt, kAt, kInterval) == DisplayState::unreachable);
	LAPILLI_CHECK(!is_current(DisplayState::unreachable));
}

LAPILLI_TEST("サービスの state をそのまま出す") {
	LAPILLI_CHECK(decide_display_state(status(ServiceState::ok), kAt, kInterval) == DisplayState::ok);
	LAPILLI_CHECK(decide_display_state(status(ServiceState::degraded), kAt, kInterval) == DisplayState::degraded);
	LAPILLI_CHECK(decide_display_state(status(ServiceState::blocked), kAt, kInterval) == DisplayState::blocked);
	LAPILLI_CHECK(decide_display_state(status(ServiceState::unknown), kAt, kInterval) == DisplayState::unknown);
}

LAPILLI_TEST("observedAt が間隔の 3 倍より古ければ stale (ちょうど 3 倍はまだ新しい)") {
	LAPILLI_CHECK(decide_display_state(status(), kAt + 3 * kInterval, kInterval) == DisplayState::ok);
	LAPILLI_CHECK(decide_display_state(status(), kAt + 3 * kInterval + 1, kInterval) == DisplayState::stale);
	LAPILLI_CHECK(!is_current(DisplayState::stale));
}

LAPILLI_TEST("間隔より先の未来の observedAt も信用しない") {
	LAPILLI_CHECK(decide_display_state(status(), kAt - kInterval, kInterval) == DisplayState::ok);
	LAPILLI_CHECK(decide_display_state(status(), kAt - kInterval - 1, kInterval) == DisplayState::stale);
}
