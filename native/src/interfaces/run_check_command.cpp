// Domain: http-interface
// @spec クラウドのセッションの 1 件を段ごとに検収する / 2. 使い方
#include "interfaces/run_check_command.hpp"

#include "session_runs/results_clone.hpp"

#include <lapilli/fs.hpp>

#include <map>
#include <optional>
#include <utility>

namespace concordia::interfaces {

namespace {

constexpr int kFailed = 1;
constexpr int kUsage = 2;
constexpr int kUndetermined = 4;
constexpr const char* kUsageText = "concordia-cli run-check --ledger <session-runs status の答えのファイル> --request <頼みの番号> --route routine|window|none\n"
								   "  [--results <結果のリポジトリの写し>] [--answer <答えのファイルの名前>] [--workflow-run <ワークフローの実行の答えのファイル>]\n";

int misuse(const CliDeps& deps, const std::string& why) {
	*deps.err << why << "\n" << kUsageText;
	return kUsage;
}

} // namespace

int run_run_check(const std::vector<std::string>& args, const CliDeps& deps) {
	std::map<std::string, std::string> given;
	for (std::size_t i = 0; i < args.size(); i += 2) {
		if (i + 1 >= args.size() || !given.emplace(args[i], args[i + 1]).second) return misuse(deps, "欄と値の組が合いません");
	}
	const auto take = [&](const char* name) {
		auto node = given.extract(name);
		return node ? std::optional(std::move(node.mapped())) : std::nullopt;
	};
	const auto ledger = take("--ledger");
	const auto request = take("--request");
	const auto route = session_runs::parse_acceptance_route(take("--route").value_or(""));
	const auto results = take("--results");
	const auto workflow_run = take("--workflow-run");
	session_runs::AcceptanceAsk ask;
	if (auto answer = take("--answer")) ask.answer = std::move(*answer);
	if (!given.empty()) return misuse(deps, "知らない欄です: " + given.begin()->first);
	if (!ledger || !request || !route) return misuse(deps, "--ledger・--request・--route が要ります");
	ask.request_id = *request;
	ask.route = *route;

	const auto read = [&](const std::string& path) {
		const auto text = deps.read_file ? deps.read_file(path) : std::nullopt;
		return text ? lapilli::json::try_parse(*text) : std::nullopt;
	};
	const auto view = read(*ledger);
	if (!view) return misuse(deps, "JSON として読めません: " + *ledger);
	const auto steps = workflow_run ? read(*workflow_run) : std::optional<Json>(std::in_place);
	if (!steps) return misuse(deps, "JSON として読めません: " + *workflow_run);
	std::optional<session_runs::ResultsPort> clone;
	if (results && !(clone = session_runs::open_results_clone(lapilli::fs::from_utf8(*results)))) return misuse(deps, "git のリポジトリではありません: " + *results);

	std::optional<session_runs::Acceptance> judged;
	try {
		judged = session_runs::judge_acceptance(*view, ask, clone ? &*clone : nullptr, *steps);
	} catch (const std::exception& error) {
		return misuse(deps, std::string("一覧か実行の記録の形が違います: ") + error.what());
	}
	if (!judged) return misuse(deps, "その番号の頼みが一覧にありません (一覧に載るのは新しい 200 件まで): " + *request);
	*deps.out << lapilli::json::stringify(session_runs::acceptance_json(*judged, ask), 2) << "\n";
	return judged->mark == session_runs::Mark::Passed ? 0 : judged->mark == session_runs::Mark::Failed ? kFailed : kUndetermined;
}

} // namespace concordia::interfaces
