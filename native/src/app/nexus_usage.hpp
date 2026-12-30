// Domain: runtime-orchestration
// 機械の一覧と使用量の集計を、連合の拠点の登録簿・タスクの台帳・画面の口につなぐ (計画の決定 68・§9)。
// Thread-safety: 起動のとき、口を開く前に 1 度だけ呼ぶ。つないだ関数はどの糸からも呼べる。
#pragma once
#include "federation/runtime.hpp"
#include "http/routes.hpp"
#include "nexus/usage.hpp"

#include <functional>
#include <string>

namespace concordia::app {

//store・federation は null でもよい (読む口は 503 か、拠点の無い一覧)。enabled なのに store が無ければ std::runtime_error
void connect_nexus_usage(http::RouteDeps& deps, nexus::UsageStore* store, federation::FederationRuntime* federation, bool enabled, std::function<void(const std::string&)> log);

//登録簿の有効な拠点
std::vector<nexus::MachineSite> machine_sites(const std::vector<federation::SiteRow>& rows, const std::vector<std::string>& connected);

} // namespace concordia::app
