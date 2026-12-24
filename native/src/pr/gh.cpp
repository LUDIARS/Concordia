// Domain: governance
// @spec PR キュー (PR Queue) / 3. 取り込み (ingestion) — A + C ハイブリッド / C. GitHub reconcile（状態確定）
// gh CLI を呼ぶ最小の口 (TS 版 src/github/gh-cli.ts の写し)。説明は gh.hpp。
#include "pr/gh.hpp"

#include <lapilli/json.hpp>
#include <lapilli/process.hpp>

namespace concordia::pr {

namespace {

#ifdef _WIN32
constexpr const char* kGhBin = "gh.exe";
#else
constexpr const char* kGhBin = "gh";
#endif

} // namespace

GhRun gh_cli_runner() {
	return [](const std::vector<std::string>& args, std::chrono::milliseconds timeout, std::size_t max_stdout) {
		lapilli::process::Spec spec;
		spec.argv.push_back(kGhBin);
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.timeout = timeout;
		spec.max_stdout = max_stdout;
		//標準エラーは読み捨てに近い扱い (最後の少しだけ持ち、例外には載せない)
		spec.max_stderr = 64u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		if (result.spawn_error) {
			//TS 版 (Node の execFile) と同じ言い方
			throw GhError(std::string("spawn ") + kGhBin + " " + (result.spawn_error->errno_name.empty() ? "failed" : result.spawn_error->errno_name));
		}
		if (result.timed_out) throw GhError(std::string(kGhBin) + " timed out after " + std::to_string(timeout.count()) + "ms");
		if (result.output_overflow) throw GhError(std::string(kGhBin) + " output exceeded " + std::to_string(max_stdout) + " bytes");
		if (result.exit_code != 0) {
			throw GhError(std::string(kGhBin) + " exited with " +
				(result.signal ? lapilli::process::signal_name(result.signal) : "code " + std::to_string(result.exit_code)));
		}
		return result.out;
	};
}

std::optional<std::string> find_pull_request_by_head(const GhRun& run, const std::string& repo_origin, const std::string& head) {
	const auto out = run({"pr", "list", "--repo", repo_origin, "--head", head, "--state", "all", "--limit", "1", "--json", "url"},
		kGhDefaultTimeout, kGhDefaultMaxBuffer);
	//TS 版は JSON.parse の失敗をそのまま投げる
	const auto parsed = lapilli::json::parse(out);
	if (!parsed.is_array() || parsed.empty()) return std::nullopt;
	const auto& first = parsed[0];
	if (!first.is_object()) return std::nullopt;
	const auto url = first.find("url");
	if (url == first.end() || !url->is_string()) return std::nullopt;
	return url->get<std::string>();
}

} // namespace concordia::pr
