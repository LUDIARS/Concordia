// Domain: session-runs
// @spec クラウドのセッションの 1 件を段ごとに検収する / 3. 段と合否
#include "session_runs/acceptance.hpp"

#include "session_runs/claims.hpp"
#include "shared/iso_time.hpp"
#include "shared/redact.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace concordia::session_runs {

namespace {

using Found = ResultsPort::Found;

constexpr std::string_view kBranchPrefix = "claude/run-";
constexpr std::string_view kBranchContract = "cc-run-branch/1";
constexpr const char* kRefresh = "写しを新しくしても無ければ不合格";

template <class T, std::size_t N>
std::string_view name_in(const std::array<std::pair<T, std::string_view>, N>& names, T value) {
	for (const auto& [each, name] : names) {
		if (each == value) return name;
	}
	return "";
}
constexpr std::array<std::pair<AcceptanceRoute, std::string_view>, 3> kRoutes = {
	{{AcceptanceRoute::Routine, "routine"}, {AcceptanceRoute::Window, "window"}, {AcceptanceRoute::None, "none"}}};
constexpr std::array<std::pair<Mark, std::string_view>, 4> kMarks = {
	{{Mark::Passed, "passed"}, {Mark::Failed, "failed"}, {Mark::Undetermined, "undetermined"}, {Mark::NotApplicable, "not_applicable"}}};

//無い欄と null は空文字
std::string text_at(const Json& row, const char* key) {
	const auto it = row.find(key);
	return it != row.end() && it->is_string() ? it->get<std::string>() : std::string();
}
const Json& object_at(const Json& row, const char* key) {
	static const Json none;
	const auto it = row.find(key);
	return it != row.end() && it->is_object() ? *it : none;
}

//欄の並びは問わない。どちらも無ければ同じ
bool same_place(const Json& left, const Json& right) {
	if (!left.is_object() || !right.is_object()) return left.is_object() == right.is_object();
	return text_at(left, "ref") == text_at(right, "ref") && text_at(left, "commit") == text_at(right, "commit") && left.value("count", Json()) == right.value("count", Json());
}

std::size_t times(std::string_view text, std::string_view part) {
	std::size_t out = 0;
	for (auto at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) ++out;
	return out;
}
//表示の前に伏せる決まりに当たる文字か、秘密鍵の囲みがあるか
bool looks_secret(const std::string& text) {
	constexpr std::string_view kHidden = "[REDACTED]";
	return text.find("PRIVATE KEY-----") != std::string::npos || times(shared::redact_secrets(text), kHidden) > times(text, kHidden);
}

class Judge {
public:
	Judge(const Json& run, const AcceptanceAsk& ask, const ResultsPort* results, const Json& workflow_run) : run_(run), ask_(ask), results_(results), workflow_run_(workflow_run) {
		const auto state = parse_run_state(text_at(run_, "state"));
		if (!state) throw std::invalid_argument("runs[].state");
		state_ = *state;
	}

	Acceptance judge() {
		stage("S1", "登録", &Judge::registered);
		stage("S2", "予約", &Judge::reserved);
		stage("S3", "起動は 1 回", &Judge::launched);
		stage("S4", "受付", &Judge::received);
		stage("S5", "実行権は 1 回", &Judge::claimed);
		stage("S6", "動いた", &Judge::ran);
		stage("S7", "終わりと片付け", &Judge::ended);
		stage("S8", "結果の場所", &Judge::placed);
		stage("S9", "答え", &Judge::answered);
		stage("S10", "反映", &Judge::reflected);
		const auto any = [&](Mark mark) { return std::ranges::any_of(out_.stages, [mark](const auto& each) { return each.mark == mark; }); };
		out_.mark = any(Mark::Failed) ? Mark::Failed : any(Mark::Undetermined) ? Mark::Undetermined : Mark::Passed;
		return std::move(out_);
	}

private:
	using Finding = std::pair<Mark, std::string>;

	//前の段が不合格なら、後の段は見ない
	void stage(const char* id, const char* name, Finding (Judge::*look)()) {
		const auto broken = std::ranges::find(out_.stages, Mark::Failed, &AcceptanceStage::mark);
		auto [mark, detail] = broken == out_.stages.end() ? (this->*look)() : Finding{Mark::Undetermined, broken->id + " が不合格なので見ていない"};
		out_.stages.push_back({id, name, mark, std::move(detail)});
	}

	[[nodiscard]] std::size_t seen(std::string_view kind) const {
		const auto& events = run_.at("events");
		return static_cast<std::size_t>(std::count_if(events.begin(), events.end(), [kind](const Json& each) { return text_at(each, "kind") == kind; }));
	}
	[[nodiscard]] bool over() const { return state_ != RunState::Reserved && state_ != RunState::Launching && state_ != RunState::Claimed && state_ != RunState::Running; }
	[[nodiscard]] std::string state_text() const {
		const auto reason = text_at(run_, "reason");
		return std::string(name_of(state_)) + (reason.empty() ? "" : " (" + reason + ")");
	}
	//1 度だけ起きるはずの事。一覧に載る記録は新しい 20 件までなので、最初の記録が無ければ数えられない
	Finding once(std::string_view kind, const std::string& good) const {
		const auto count = seen(kind);
		if (count > 1) return {Mark::Failed, std::string(kind) + " の記録が " + std::to_string(count) + " つある"};
		if (seen("reserved") == 0) return {Mark::Undetermined, "最初の記録が残っていないので、回数を数えられない"};
		if (count == 1) return {Mark::Passed, good};
		return over() ? Finding{Mark::Failed, "起きないまま " + state_text() + " になった"} : Finding{Mark::Undetermined, "まだ起きていない。いまは " + state_text()};
	}

	Finding registered() {
		if (state_ == RunState::Denied) return {Mark::Failed, "断られた: " + state_text()};
		const auto& workflow = object_at(run_, "workflow");
		return {Mark::Passed, text_at(workflow, "id") + "@" + text_at(workflow, "version") + " の範囲に入り、鍵が出た"};
	}
	Finding reserved() { return once("reserved", "予約は 1 つ"); }
	Finding launched() { return once("launching", "起動の許しは 1 つ。できたセッションの数は、クラウドの画面で人が数える"); }

	Finding received() {
		const auto& receipt = object_at(run_, "receipt");
		const auto result = text_at(receipt, "result");
		if (result == "refused") return {Mark::Failed, "起動口が断った"};
		if (ask_.route == AcceptanceRoute::None) return {Mark::NotApplicable, "AI を使わない経路"};
		if (result == "accepted" && !text_at(receipt, "remoteId").empty()) return {Mark::Passed, "受付の番号がある"};
		if (ask_.route == AcceptanceRoute::Window) {
			return result == "unknown" ? Finding{Mark::Passed, "窓の中は読めないので unknown が正しい"} : Finding{Mark::Undetermined, "受付の記録が無い"};
		}
		if (result.empty() && !over()) return {Mark::Undetermined, "受付の記録がまだ無い"};
		return {Mark::Failed, "受付の番号を受け取れていない"};
	}

	Finding claimed() {
		auto found = once("claimed", "実行権は 1 つのランナーだけが取った");
		if (found.first != Mark::Passed) return found;
		const auto launch = shared::parse_iso_ms(text_at(run_, "launchedAt"));
		const auto claim = shared::parse_iso_ms(text_at(run_, "claimedAt"));
		if (!launch || !claim) return {Mark::Undetermined, "起動か実行権の時刻が無い"};
		if (*claim < *launch || *claim - *launch > kClaimWithinMs) return {Mark::Failed, "起動から 15 分以内ではない"};
		return {Mark::Passed, found.second + "。起動から " + std::to_string((*claim - *launch) / 1000) + " 秒"};
	}

	Finding ran() {
		if (seen("running") > 0) return {Mark::Passed, "動いている報告が届いた"};
		if (!over()) return {Mark::Undetermined, "動いている報告がまだ無い"};
		//すぐ終わる製品は、報告の前に結果が届く
		if (const auto finish = finish_body(); finish.is_object() && finish.value("productStarted", Json()) == Json(true)) return {Mark::Passed, "報告の前に終わった。結果に、製品を始めたと書いてある"};
		if (state_ == RunState::Succeeded) return {Mark::Undetermined, "報告の前に終わった。製品を始めたかは、結果の写しが要る"};
		return {Mark::Failed, "動かないまま " + state_text() + " になった"};
	}

	Finding ended() {
		if (!over()) return {Mark::Undetermined, "まだ終わっていない。いまは " + state_text()};
		if (state_ != RunState::Succeeded) return {Mark::Failed, "終わり方が " + state_text() + (object_at(run_, "resolution").is_object() ? "。人が書いた結論は合格に数えない" : "")};
		const auto& cleanup = object_at(run_, "cleanup");
		if (text_at(cleanup, "state") != "clean" || cleanup.value("remaining", Json()) != Json(0)) return {Mark::Failed, "片付けが終わっていない"};
		return {Mark::Passed, "成功で終わり、残ったプロセスは 0"};
	}

	//枝の run.json。読めた時だけ object
	Json document() {
		const auto commit = text_at(object_at(run_, "evidence"), "commit");
		if (results_ == nullptr || commit.empty()) return nullptr;
		const auto text = results_->read(commit, "run.json");
		if (text.found != Found::Yes) return nullptr;
		return lapilli::json::try_parse(text.text).value_or(Json());
	}
	Json finish_body() {
		const auto root = document();
		return root.is_object() ? object_at(object_at(root, "finish"), "body") : Json();
	}

	Finding placed() {
		const auto& evidence = object_at(run_, "evidence");
		if (!evidence.is_object()) {
			if (ask_.route == AcceptanceRoute::None) return {Mark::NotApplicable, "枝で戻さない経路"};
			return over() ? Finding{Mark::Failed, "台帳に、結果を置いた場所が無い"} : Finding{Mark::Undetermined, "まだ終わっていない"};
		}
		const auto ref = text_at(evidence, "ref");
		const auto commit = text_at(evidence, "commit");
		if (results_ == nullptr) return {Mark::Undetermined, "結果の写しを渡していない"};
		const auto listing = results_->list(commit);
		if (listing.found == Found::Unreadable) return {Mark::Undetermined, "写しを読めない"};
		if (listing.found == Found::No) return {Mark::Undetermined, "コミットが写しに無い。" + std::string(kRefresh)};
		const auto root = document();
		if (!root.is_object() || text_at(root, "contract") != kBranchContract) return {Mark::Failed, "run.json が無いか、形が違う"};
		const auto attempt = text_at(root, "attemptId");
		if (!attempt.starts_with(text_at(run_, "ledgerEpoch") + ".") || ref != std::string(kBranchPrefix) + lapilli::crypto::sha256_hex(attempt)) return {Mark::Failed, "run.json の試行が、台帳の枝の物ではない"};
		const auto& finish = object_at(root, "finish");
		if (text_at(object_at(finish, "body"), "outcome") != "succeeded") return {Mark::Failed, "run.json の結果が、台帳の結果と違う"};
		if (!same_place(object_at(finish, "files"), object_at(evidence, "files"))) return {Mark::Failed, "run.json のファイルの場所が、台帳と違う"};
		return {Mark::Passed, text_at(evidence, "repository") + " の " + ref + " に、同じ試行の結果がある"};
	}

	Finding answered() {
		const auto& evidence = object_at(run_, "evidence");
		const auto& files = object_at(evidence, "files");
		if (!files.is_object()) {
			const auto problem = text_at(evidence, "filesProblem");
			if (ask_.route == AcceptanceRoute::None && (problem.empty() || problem == "none")) return {Mark::NotApplicable, "ファイルを作らない製品"};
			if (!over()) return {Mark::Undetermined, "まだ終わっていない"};
			return {Mark::Failed, "答えのファイルが無い" + (problem.empty() ? "" : " (" + problem + ")")};
		}
		if (results_ == nullptr) return {Mark::Undetermined, "結果の写しを渡していない"};
		const auto commit = text_at(files, "commit");
		const auto listing = results_->list(commit);
		if (listing.found == Found::Unreadable) return {Mark::Undetermined, "写しを読めない"};
		if (listing.found == Found::No) return {Mark::Undetermined, "ファイルのコミットが写しに無い。" + std::string(kRefresh)};
		if (Json(listing.paths.size()) != files.value("count", Json())) return {Mark::Failed, "ファイルの数が台帳と違う"};
		const bool needs_answer = ask_.route != AcceptanceRoute::None;
		if (needs_answer && std::ranges::find(listing.paths, ask_.answer) == listing.paths.end()) return {Mark::Failed, ask_.answer + " が無い"};
		for (const auto& path : listing.paths) {
			const auto text = results_->read(commit, path);
			if (text.found != Found::Yes) return {Mark::Undetermined, path + " を読めない"};
			if (needs_answer && path == ask_.answer && text.text.find_first_not_of(" \t\r\n") == std::string::npos) return {Mark::Failed, path + " が空"};
			if (looks_secret(text.text)) return {Mark::Failed, path + " に秘密らしい文字がある"};
		}
		if (const auto root = document(); root.is_object() && looks_secret(lapilli::json::stringify(root))) return {Mark::Failed, "run.json に秘密らしい文字がある"};
		return {Mark::Passed, std::to_string(listing.paths.size()) + " 件のファイルがあり、秘密らしい文字は無い"};
	}

	Finding reflected() {
		const auto& attempt = object_at(run_, "workflowAttempt");
		if (!attempt.is_object()) return {Mark::Undetermined, "ワークフローからの頼みではない。頼んだ側に 1 度だけ届いたかを人が見る"};
		if (!workflow_run_.is_object()) return {Mark::Undetermined, "ワークフローの実行の記録を渡していない"};
		if (text_at(workflow_run_.at("run"), "id") != text_at(attempt, "workflowRunId")) return {Mark::Undetermined, "渡された記録は、別の実行の物"};
		const auto node = text_at(attempt, "nodeId");
		const Json* mine = nullptr;
		std::size_t linked = 0;
		std::size_t same_step = 0;
		for (const auto& kick : workflow_run_.at("kicks")) {
			if (text_at(kick, "state") == node) ++same_step;
			if (text_at(kick, "request") != ask_.request_id) continue;
			++linked;
			mine = &kick;
		}
		if (linked == 0) return {Mark::Failed, "段の記録に、この頼みが無い"};
		if (linked > 1) return {Mark::Failed, "この頼みを、" + std::to_string(linked) + " つの働きかけが受け取っている"};
		if (!over()) return {Mark::Undetermined, "まだ終わっていない"};
		if (const auto error = text_at(*mine, "error"); !error.empty()) return {Mark::Failed, "台帳は成功なのに、段は " + error};
		if (text_at(*mine, "finishedAt").empty()) return {Mark::Undetermined, "段がまだ結果を受けていない。記録を取り直しても同じなら不合格"};
		if (same_step > 1) return {Mark::Undetermined, "同じ段が " + std::to_string(same_step) + " 回動いている。繰り返す作りかを人が見る"};
		return {Mark::Passed, "段が結果を 1 度だけ受けた。答えの文を次の段が使うことは、まだ見ていない"};
	}

	const Json& run_;
	const AcceptanceAsk& ask_;
	const ResultsPort* results_;
	const Json& workflow_run_;
	RunState state_ = RunState::Denied;
	Acceptance out_;
};

} // namespace

std::optional<AcceptanceRoute> parse_acceptance_route(std::string_view text) {
	for (const auto& [each, name] : kRoutes) {
		if (name == text) return each;
	}
	return std::nullopt;
}
std::string_view name_of(AcceptanceRoute value) { return name_in(kRoutes, value); }
std::string_view name_of(Mark value) { return name_in(kMarks, value); }

std::optional<Acceptance> judge_acceptance(const Json& view, const AcceptanceAsk& ask, const ResultsPort* results, const Json& workflow_run) {
	const auto& runs = view.at("runs");
	const auto run = std::find_if(runs.begin(), runs.end(), [&](const Json& each) { return text_at(each, "requestId") == ask.request_id; });
	if (run == runs.end()) return std::nullopt;
	return Judge(*run, ask, results, workflow_run).judge();
}

Json acceptance_json(const Acceptance& value, const AcceptanceAsk& ask) {
	Json stages = Json::array();
	for (const auto& each : value.stages) stages.push_back(Json{{"id", each.id}, {"name", each.name}, {"result", name_of(each.mark)}, {"detail", each.detail}});
	Json people = Json::array();
	if (ask.route != AcceptanceRoute::None) {
		people.push_back("クラウドの画面で、この頼みで増えたセッションが 1 つだけか");
		people.push_back("使用量が、起動した数の分だけ増えたか");
	}
	people.push_back("渡した写しが、台帳にあるリポジトリの物で、非公開か");
	people.push_back("答えの中身が、頼んだことに合っているか");
	//正式な合格は人が決める。ここからは出さない
	return Json{{"contract", "cc-run-acceptance/1"}, {"requestId", ask.request_id}, {"route", name_of(ask.route)}, {"machine", name_of(value.mark)}, {"formal", false}, {"stages", std::move(stages)}, {"people", std::move(people)}};
}

} // namespace concordia::session_runs
