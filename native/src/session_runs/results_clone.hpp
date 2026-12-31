// Domain: session-runs
// 結果のリポジトリの写し (clone) を git で読む。書かず、通信もしない (spec/feature/session-run-acceptance.md 第 4 章)。
#pragma once
#include "session_runs/acceptance.hpp"

#include <filesystem>
#include <optional>

namespace concordia::session_runs {

//folder が git のリポジトリでなければ nullopt
std::optional<ResultsPort> open_results_clone(const std::filesystem::path& folder);

} // namespace concordia::session_runs
