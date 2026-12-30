// Domain: http-interface
// ワーカーが運んだオートループの頼み (契約 cc-loop/1、spec/feature/worker-gate.md 第 10 章) に答える所。
// 本文は {"contract":"cc-loop/1","op":…,"params":…}。中身と答えは、拠点のトークンで名乗る口 (/v1/nexus/{loop,settings,cards,answers}) と同じ。
//   status・claim・results   auto_loop_routes.hpp
//   settings                 nexus_settings_routes.hpp
//   cards・answers・ack      nexus_routes.hpp
// 旗 CONCORDIA_NEXUS_LOOP が切なら、どの op も 503 nexus_loop_disabled。知らない op は 404。
// Thread-safety: 状態を持たない
#pragma once
#include "http/auto_loop_routes.hpp"
#include "http/nexus_routes.hpp"
#include "http/nexus_settings_routes.hpp"
#include "session_runs/answers.hpp"

#include <string>
#include <string_view>

namespace concordia::http {

inline constexpr std::string_view kLoopContract = "cc-loop/1";

struct LoopCallDeps {
	AutoLoopRouteDeps loop;
	NexusSettingsRouteDeps settings;
	NexusRouteDeps nexus;
};

//site は、本文でなく接続の身元から決めた拠点
session_runs::CallAnswer answer_loop_call(const LoopCallDeps& deps, const std::string& site, const std::string& body);

} // namespace concordia::http
