// Domain: daily-goal-run
#include "daily_goals/git_log.hpp"

#include <lapilli/process.hpp>

#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::daily_goals {

std::vector<std::string> commit_log_args(std::int64_t since) {
	return {"log", "--branches", "--since=@" + std::to_string(since / 1000), "--format=%H%x09%ct%x09%s", "-n", "200", "--"};
}

std::string run_git(const std::string& repo_path, const std::vector<std::string>& args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", repo_path};
	spec.argv.insert(spec.argv.end(), args.begin(), args.end());
	spec.timeout = std::chrono::milliseconds(15'000);
	spec.max_stdout = 1u << 20;
	spec.max_stderr = 16u << 10;
	spec.stderr_tail_only = true;
	auto result = lapilli::process::run(spec);
	if (!result.ok()) throw std::runtime_error("git log failed");
	return std::move(result.out);
}

} // namespace concordia::daily_goals
