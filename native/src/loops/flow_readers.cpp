// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 4. 読み手
#include "loops/readers.hpp"

#include "gen5/cycle.hpp"
#include "gen5/status.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace concordia::loops {

using org::Json;

namespace {

constexpr std::int64_t kMinuteMs = 60'000;

struct TurnView {
	std::string_view who;
	std::string_view what;
};
//Gen5 の段ごとの、だれの番か (1〜8)
constexpr std::array<TurnView, 8> kGen5Turns = {{
	{"Ingenium", "自動で遊んだ感想が届くのを待っています。"},
	{"Ingenium", "感想がまとまり、議論へ進むのを待っています。"},
	{"Discutere", "議論がまとまり、改善の提案が出るのを待っています。"},
	{"改善の提案を振り分ける側", "提案が Conflux へ渡るのを待っています。C++ 版には、ここを動かす手がまだありません。"},
	{"Conflux", "試作が採用されるのを待っています。"},
	{"Actio", "スプリントで実装が始まるのを待っています。"},
	{"Revisor", "審査の結果とマージの知らせを待っています。"},
	{"Ingenium", "もう一度、自動で遊ぶのを待っています。C++ 版には、ここを動かす手がまだありません。"},
}};

//段に入った時刻。段の記録がこの段を指していればその時刻、無ければ段の最後の知らせ
std::int64_t entered_at(const std::vector<gen5::Signal>& signals, const gen5::StepView& step) {
	for (const auto& signal : signals) {
		if (signal.source == gen5::kCcSource && signal.kind == gen5::kStageKind && gen5::parse_stage_summary(signal.summary) == step.id) return signal.observed_at;
	}
	return step.last_event ? step.last_event->observed_at : 0;
}

std::optional<Item> project_item(const gen5::ProjectCodeCandidate& project, const std::vector<gen5::Signal>& signals, std::int64_t now_ms) {
	const auto judged = gen5::judge_steps(gen5::steps(), signals, now_ms);
	if (!judged.current_step) return std::nullopt;
	const auto& step = judged.steps.at(static_cast<std::size_t>(*judged.current_step - 1));
	const auto& turn = kGen5Turns.at(static_cast<std::size_t>(step.id - 1));
	Item item;
	item.key = project.code;
	item.project = project.code;
	item.label = project.project;
	item.code = std::to_string(step.id);
	item.since = entered_at(signals, step);
	item.due_at = (step.last_event ? step.last_event->observed_at : *item.since) + step.stalled_after_minutes * kMinuteMs;
	item.condition = step.state == gen5::StepState::Stalled ? Condition::late : Condition::moving;
	item.who = turn.who;
	item.what = std::string(turn.what) + std::to_string(step.stalled_after_minutes / 60) + " 時間知らせが無ければ「遅れている」になります。";
	if (const auto cycle = gen5::judge_cycle(signals)) item.lap = cycle->number;
	return item;
}

std::string repository_name(const std::string& repository) {
	const auto slash = repository.find_last_of('/');
	return slash == std::string::npos ? repository : repository.substr(slash + 1);
}

void describe_review(Item& item, const pr::LocalPr& pr) {
	item.who = "Revisor";
	if (pr.human_question) {
		item.condition = Condition::human;
		item.who = "作った側の人";
		item.what = "審査から質問が来ています。答えるまで進みません。";
	} else if (pr.check_status == "action_required") {
		item.condition = Condition::human;
		item.who = "作った側";
		item.what = "審査が「要対応」で止まりました。直すか、進めるかを決めるのを待っています。";
	} else if (pr.check_status == "failed") {
		item.who = "作った側";
		item.what = "審査に落ちました。直して、もう一度審査に出すのを待っています。";
	} else if (pr.check_status == "test_ok") {
		item.who = "Revisor か、マージする人";
		item.what = "審査に合格しました。マージされるのを待っています。";
	} else if (pr.check_status == "running") {
		item.what = "審査をしています。";
	} else if (pr.check_status == "queued") {
		item.what = "審査の順番を待っています。";
	} else {
		item.condition = Condition::unknown;
		item.who = "分かりません";
		item.what = "Revisor が、知らない状態「" + pr.check_status + "」を返しました。";
	}
}

std::int64_t whole(double value) { return static_cast<std::int64_t>(std::llround(value)); }

Item run_item(const Json& run) {
	const auto text = [&](const char* key) { return run.contains(key) && run.at(key).is_string() ? run.at(key).get<std::string>() : std::string(); };
	const auto flag = [&](const char* key) { return run.contains(key) && run.at(key) == true; };
	Item item;
	const auto status = text("status");
	item.key = text("id");
	item.project = text("project");
	item.label = text("title").empty() ? text("flowSummary") : text("title");
	item.since = shared::parse_iso_ms(text("enteredAt"));
	item.changed_at = shared::parse_iso_ms(text("updatedAt"));
	if (run.contains("visits") && run.at("visits").is_number_integer() && run.at("visits") > 0) item.lap = run.at("visits").get<std::int64_t>();
	item.who = "頼んだ相手";
	item.what = text("stateText");
	for (const auto& more : {text("why"), text("next")}) {
		if (!more.empty()) item.what += "。" + more;
	}
	if (!item.what.empty()) item.what += "。";
	if (status == "completed" || status == "failed" || status == "cancelled" || status == "timed_out") {
		item.code = status;
		item.ended = true;
	} else if (flag("unsure")) {
		item.code = "probe";
		item.condition = Condition::unknown;
		item.who = "分かりません";
	} else if (status == "waiting_person" || status == "blocked" || status == "paused") {
		item.code = "person";
		item.who = "決められた役割の人";
		item.condition = status == "paused" ? Condition::resting : Condition::human;
	} else {
		item.code = "ask";
		item.condition = flag("stalled") ? Condition::late : Condition::moving;
	}
	return item;
}

} // namespace

Items read_gen5(const gen5::SqliteGen5Store& store, std::int64_t now_ms) {
	Items out;
	const auto projects = store.list();
	for (const auto& project : projects) {
		if (auto item = project_item(project, store.signals(project.code, projects), now_ms)) out.push_back(std::move(*item));
	}
	return out;
}

std::vector<PastLap> gen5_laps(org::Tx& tx, const std::vector<std::string>& project_codes) {
	if (!tx.has_table("management_events")) return {};
	std::vector<Recorded> starts;
	for (const auto& code : project_codes) {
		for (const auto& row : tx.query("SELECT summary, observed_at FROM management_events WHERE project_code=? AND source=? AND kind=? ORDER BY seq",
				 {code, gen5::kCcSource, gen5::kCycleKind}, {"observed_at"})) {
			if (const auto number = gen5::parse_cycle_summary(row.at("summary").get<std::string>())) starts.push_back({0, *number, "1", "", row.at("observed_at").get<std::int64_t>()});
		}
	}
	std::ranges::stable_sort(starts, {}, &Recorded::at);
	return past_laps(starts);
}

Items review_items(const std::vector<pr::LocalPr>& prs) {
	Items out;
	for (const auto& pr : prs) {
		Item item;
		item.key = pr.id;
		item.project = repository_name(pr.repository);
		item.label = item.project + " #" + std::to_string(whole(pr.number));
		item.changed_at = shared::parse_iso_ms(pr.updated_at);
		if (pr.status == "merged" || pr.status == "closed") {
			item.code = pr.status;
			item.ended = true;
		} else {
			item.code = pr.check_status;
			describe_review(item, pr);
		}
		out.push_back(std::move(item));
	}
	return out;
}

Items ana_items(const Json& runs) {
	Items out;
	if (!runs.contains("runs") || !runs.at("runs").is_array()) return out;
	for (const auto& run : runs.at("runs")) out.push_back(run_item(run));
	return out;
}

} // namespace concordia::loops
