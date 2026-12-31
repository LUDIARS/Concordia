// Domain: session-runs
// @spec クラウドのセッションの 1 件を段ごとに検収する / 4. 結果の写し
#include "session_runs/results_clone.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>

#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

namespace concordia::session_runs {

namespace {

using Found = ResultsPort::Found;

lapilli::process::Result git(const std::filesystem::path& folder, std::vector<std::string> args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", lapilli::fs::to_utf8(folder)};
	spec.argv.insert(spec.argv.end(), std::make_move_iterator(args.begin()), std::make_move_iterator(args.end()));
	//足りない物を取りに行かせず、呼び出し元の git の作業場所も継がない
	spec.env = {{"GIT_NO_LAZY_FETCH", "1"}, {"GIT_ALLOW_PROTOCOL", "none"}, {"GIT_TERMINAL_PROMPT", "0"}, {"GIT_OPTIONAL_LOCKS", "0"}, {"GIT_NO_REPLACE_OBJECTS", "1"}, {"LC_ALL", "C"}};
	spec.env_remove = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_NAMESPACE", "GIT_SHALLOW_FILE"};
	spec.timeout = std::chrono::seconds(30);
	spec.max_stdout = 64u << 20;	//枝に置けるファイルは合わせて 50 MB まで
	spec.max_stderr = 64u << 10;
	spec.stderr_tail_only = true;
	return lapilli::process::run(spec);
}
bool could_not_look(const lapilli::process::Result& result) { return result.spawn_error || result.timed_out || result.cancelled || result.output_overflow; }

bool is_commit(std::string_view text) { return (text.size() == 40 || text.size() == 64) && text.find_first_not_of("0123456789abcdef") == std::string_view::npos; }

Found has(const std::filesystem::path& folder, const std::string& commit) {
	if (!is_commit(commit)) return Found::No;
	const auto looked = git(folder, {"cat-file", "-e", commit + "^{commit}"});
	return looked.ok() ? Found::Yes : could_not_look(looked) ? Found::Unreadable : Found::No;
}

} // namespace

std::optional<ResultsPort> open_results_clone(const std::filesystem::path& folder) {
	if (!git(folder, {"rev-parse", "--git-dir"}).ok()) return std::nullopt;
	ResultsPort out;
	out.list = [folder](const std::string& commit) {
		ResultsPort::Listing listing{has(folder, commit), {}};
		if (listing.found != Found::Yes) return listing;
		const auto looked = git(folder, {"ls-tree", "-r", "-z", "--name-only", "--full-tree", commit});
		if (!looked.ok()) return ResultsPort::Listing{};
		for (std::size_t start = 0; start < looked.out.size();) {
			const auto end = std::min(looked.out.find('\0', start), looked.out.size());
			listing.paths.push_back(looked.out.substr(start, end - start));
			start = end + 1;
		}
		return listing;
	};
	out.read = [folder](const std::string& commit, const std::string& path) {
		if (const auto found = has(folder, commit); found != Found::Yes) return ResultsPort::Text{found, {}};
		auto looked = git(folder, {"cat-file", "blob", commit + ":" + path});
		if (looked.ok()) return ResultsPort::Text{Found::Yes, std::move(looked.out)};
		return ResultsPort::Text{could_not_look(looked) ? Found::Unreadable : Found::No, {}};
	};
	return out;
}

} // namespace concordia::session_runs
