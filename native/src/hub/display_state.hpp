// Domain: service-hub
// Cc の表示の状態 (hub-status §3)。サービスが返す 4 つに、Cc 側だけの unreachable / stale を足す。
#pragma once
#include "hub/hub_status.hpp"

#include <cstdint>
#include <optional>

namespace concordia::hub {

enum class DisplayState { ok, degraded, blocked, unknown, unreachable, stale };

const char* display_state_name(DisplayState state) noexcept;

//read が nullopt なら unreachable。observedAt が間隔の 3 倍より古い、または間隔より先の未来なら stale
DisplayState decide_display_state(const std::optional<HubStatus>& read, std::int64_t now_ms, std::int64_t interval_ms);

//今の値として見せてよい (unreachable / stale でない) か
bool is_current(DisplayState state) noexcept;

} // namespace concordia::hub
