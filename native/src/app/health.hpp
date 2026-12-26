// Domain: runtime-orchestration
// GET /v1/health の応答 (起動確認と、どちらの実装が動いているかの確認に使う)。
#pragma once
#include "config/mode.hpp"

#include <lapilli/json.hpp>

#include <string>

namespace concordia::app {

inline constexpr const char* kVersion = "3.1.0-native.0";

lapilli::Json health_json(const config::ModeDecision& mode, std::size_t hub_services);

//CONCORDIA_HOST が loopback か (TS 版と同じく、内部の口は loopback にだけ置く)
bool is_loopback_host(const std::string& host);

} // namespace concordia::app
