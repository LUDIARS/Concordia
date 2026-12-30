// Domain: runtime-orchestration
// 死活の応答。どちらも記憶にある値だけで答える (DB・ファイル・外への通信を使わない)。
//   GET /api/health・/health  {ok, service, version}。service は起動定義の code (AIFormat RULE_SRE §2.1)
//   GET /v1/health            それに動作モードと実装を足したもの (起動確認と、どちらの実装が動いているかの確認に使う)
#pragma once
#include "config/mode.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::app {

inline constexpr const char* kServiceCode = "concordia";
inline constexpr const char* kUnknownVersion = "unknown";

//いま走っているプロセスの版: Excubitor が起動のときに渡す EXCUBITOR_SERVICE_VERSION。無ければ "unknown" (版は書き込んでおかない)
std::string running_version(const std::function<std::optional<std::string>(const char*)>& env);

lapilli::Json liveness_json(const std::string& version);
lapilli::Json health_json(const config::ModeDecision& mode, std::size_t hub_services, const std::string& version);

//CONCORDIA_HOST が loopback か (TS 版と同じく、内部の口は loopback にだけ置く)
bool is_loopback_host(const std::string& host);

} // namespace concordia::app
