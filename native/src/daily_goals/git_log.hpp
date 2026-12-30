// Domain: daily-goal-run
// 証跡にする commit の読み方。管制の機械で読むときも、環境のワーカーが読むときも (worker/reads.hpp)、同じ物を使う。
// Thread-safety: 関数だけ
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace concordia::daily_goals {

//since (ミリ秒) から後の、ローカル branch 全体の commit。sha・時刻・件名を tab で区切る
std::vector<std::string> commit_log_args(std::int64_t since);
//git -C <repo> <args>。15 秒・1 MB まで。失敗は投げる
std::string run_git(const std::string& repo_path, const std::vector<std::string>& args);

} // namespace concordia::daily_goals
