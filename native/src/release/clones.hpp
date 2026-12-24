// Domain: governance
// @spec Develop confirm flow
// 確認で使う main 系・develop 系のクローンの場所、git の操作、ビルド (P7f)。TS 版の次の写し:
//   - src/release/clone-paths.ts (main 系は <root>/<Repo>、develop 系は <root>/develop/<Repo>。.git があるものだけ)
//   - src/release/git-ops.ts (クローンを書き換えるのはここだけ。main 系のブランチは切り替えない。main への反映は ff だけ)
//   - src/release/build.ts・npm-runner.ts (package.json に build があれば npm ci → npm run build、無ければビルドしない)
// git と npm はシェルを通さずに起動する (lapilli::process)。git は 120 秒、npm はそれぞれ 15 分で打ち切る。
// 失敗の文言は TS 版 (execFile の err.stderr || err.message) に合わせ、stderr が空なら "Command failed: <コマンド>"。
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::release {

// ---- クローンの場所 ----

inline constexpr const char* kDevelopDir = "develop";

struct ClonePaths {
	std::optional<std::string> main;
	std::optional<std::string> develop;
};

//先に見つかったルートのものを採る (TS 版 resolveClonePaths)
ClonePaths resolve_clone_paths(const std::string& repo_name, const std::vector<std::string>& workspace_roots);
//"owner/repo" の repo の部分
std::string repo_name_from_origin(const std::string& repo_origin);
//パスの 1 片として安全な名前か (TS 版 isSafeRepoName)
bool is_safe_repo_name(const std::string& value);
//"owner/repo" か "repo" の全部の片が安全か (TS 版 isSafeRepoOrigin)
bool is_safe_repo_origin(const std::string& value);

// ---- git ----

struct GitResult {
	bool ok = false;
	std::string stdout_text;
	std::optional<std::string> error;
};

//cwd で git を 1 回動かす (テストで差し替える)。失敗も GitResult で返す
using GitCommand = std::function<GitResult(const std::string& cwd, const std::vector<std::string>& args)>;

inline constexpr std::chrono::milliseconds kGitTimeout{120000};
GitCommand git_process_command(std::chrono::milliseconds timeout = kGitTimeout);

bool is_dirty(const GitCommand& git, const std::string& cwd);
//develop クローンを origin/develop に合わせる。未コミットの変更があれば何もせずに失敗。成功なら stdout が HEAD
GitResult sync_develop_clone(const GitCommand& git, const std::string& cwd);
//確認した develop の SHA をそのまま main へ ff で反映する (作業ツリーは動かさず、force-with-lease で push)
GitResult promote_develop_to_main(const GitCommand& git, const std::string& cwd, const std::string& approved_develop_sha);
//main 系クローンを origin/main に合わせる。未コミットの変更・別ブランチなら reset せずに失敗 (警告として扱う)
GitResult sync_main_clone(const GitCommand& git, const std::string& cwd);

// ---- ビルド ----

struct NpmInvocation {
	std::string executable;
	std::vector<std::string> args;
	bool operator==(const NpmInvocation&) const = default;
};

//TS 版 createNpmInvocation (Windows は ComSpec の cmd.exe から npm.cmd。ComSpec が無ければ throw)
NpmInvocation create_npm_invocation(const std::vector<std::string>& args, bool windows,
	const std::function<std::optional<std::string>(const char*)>& env);

//npm を 1 回動かす。失敗は NpmFailure を投げる (テストで差し替える)
struct NpmFailure : std::runtime_error {
	NpmFailure(std::string stderr_text, const std::string& message) : std::runtime_error(message), stderr_text(std::move(stderr_text)) {}
	std::string stderr_text;
};
using NpmCommand = std::function<void(const std::string& cwd, const std::vector<std::string>& args, std::chrono::milliseconds timeout)>;
NpmCommand npm_process_command();

inline constexpr std::chrono::milliseconds kBuildTimeout{15 * 60 * 1000};

struct BuildResult {
	bool ok = false;
	bool ran = false;	//false はビルドの script が無いので飛ばした
	std::optional<std::string> error;
};

bool has_build_script(const std::string& repo_path);
BuildResult build_clone(const std::string& repo_path, const NpmCommand& npm);

} // namespace concordia::release
