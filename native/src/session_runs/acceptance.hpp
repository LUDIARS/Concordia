// Domain: session-runs
// 本物で動かした 1 件を、段ごとに合否へ分ける (spec/feature/session-run-acceptance.md)。読んだ物だけから決める純関数で、台帳も外も変えない。
// - 証拠が無い段は「判定できない」。合格に寄せない (CC-RUN-ACC-01)
// - 全部の段が合格でも正式な合格ではない。答えの中身と最後の合否は人が決める (CC-RUN-ACC-02)
#pragma once
#include "session_runs/contract.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::session_runs {

//どこから起動したか。受付の番号が返るかと、答えのファイルが要るかが変わる
enum class AcceptanceRoute {
	Routine,	//クラウドのルーティンの API
	Window,	//窓で開いた CLI。受付は読めないので unknown が正しい
	None,	//AI を使わない製品
};
std::optional<AcceptanceRoute> parse_acceptance_route(std::string_view text);
std::string_view name_of(AcceptanceRoute value);

enum class Mark { Passed, Failed, Undetermined, NotApplicable };
std::string_view name_of(Mark value);

//結果のリポジトリの写しを読む口
struct ResultsPort {
	enum class Found { Yes, No, Unreadable };
	struct Text {
		Found found = Found::Unreadable;
		std::string text;
	};
	struct Listing {
		Found found = Found::Unreadable;	//No はコミットが写しに無い
		std::vector<std::string> paths;
	};
	std::function<Listing(const std::string& commit)> list;
	std::function<Text(const std::string& commit, const std::string& path)> read;
};

struct AcceptanceAsk {
	std::string request_id;
	AcceptanceRoute route = AcceptanceRoute::Routine;
	std::string answer = "answer.md";
};

struct AcceptanceStage {
	std::string id;
	std::string name;
	Mark mark = Mark::Undetermined;
	std::string detail;
};
struct Acceptance {
	Mark mark = Mark::Undetermined;	//Passed は「機械で見られる段は全部合格」まで
	std::vector<AcceptanceStage> stages;
};

//view は GET /v1/admin/session-runs の答え、workflow_run はワークフローの実行 1 件の答え (null なら無し)。頼みが一覧に無ければ nullopt。形が違えば throw (Json の例外)
std::optional<Acceptance> judge_acceptance(const Json& view, const AcceptanceAsk& ask, const ResultsPort* results, const Json& workflow_run);

//人が見る物も並べた記録。秘密らしい文字の値は載せない
Json acceptance_json(const Acceptance& value, const AcceptanceAsk& ask);

} // namespace concordia::session_runs
