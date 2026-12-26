// Domain: governance
// gh CLI を呼ぶ最小の口 (TS 版 src/github/gh-cli.ts の GhRunner と、PR の一覧の読み取り findPullRequestByHead の写し)。
//   - シェルを通さず argv のまま起動する (PATH で gh を探す。Windows は gh.exe)。時間の上限と出力の上限を付ける
//   - 失敗 (gh が無い・0 以外で終わった・時間切れ・出力が多すぎる) は GhError。本文 (標準出力・標準エラー) は例外に載せない
//   - GitHub の資格情報は持たない。gh の認証が正本 (TS 版と同じ)
// テストは GhRun を差し替える。
#pragma once
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::pr {

class GhError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//gh の引数 (gh 自身は含めない) → 標準出力。失敗は GhError
using GhRun = std::function<std::string(const std::vector<std::string>& args, std::chrono::milliseconds timeout, std::size_t max_stdout)>;

//TS 版 ghCliRunner の既定 (20 秒・8MB)
inline constexpr std::chrono::milliseconds kGhDefaultTimeout{20000};
inline constexpr std::size_t kGhDefaultMaxBuffer = 8u << 20;

//本物の gh (lapilli::process::run)
GhRun gh_cli_runner();

//TS 版 findPullRequestByHead: gh pr list --repo <origin> --head <head> --state all --limit 1 --json url の最初の url
std::optional<std::string> find_pull_request_by_head(const GhRun& run, const std::string& repo_origin, const std::string& head);

} // namespace concordia::pr
