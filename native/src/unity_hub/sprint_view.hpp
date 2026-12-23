// スプリントの見せ方 (TS 版 domain/sprint-view.ts、計画の決定 67)。正本は Actio で、数え方は Breviarium と同じ:
//   - 経過率: 開始日から終了日までのうち、Actio が数えた日 (JST の暦日) までに過ぎた割合。終了日からは 1
//   - 消化率: 完了 / (全件 − 中止)。プロジェクトのタスクが無ければスプリント全体で数える
// Thread-safety: 純関数だけ
#pragma once
#include "unity_hub/upstreams.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

std::optional<double> completed_ratio(const ActiveSprint& sprint);
Json sprint_view(const std::string& project, const SprintState& state, std::vector<SprintTask> tasks,
	const std::function<std::optional<std::string>(const std::string& task_id)>& url_of);

} // namespace concordia::unity_hub
