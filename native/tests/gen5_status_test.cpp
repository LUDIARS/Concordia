// Domain: gen5-flow
// Gen5 のステップ表と状態の判定 (TS 版 src/gen5-flow/domain/status.test.ts と同じ場合)
#include "gen5/status.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>
#include <regex>

using namespace concordia::gen5;

namespace {

constexpr std::int64_t kMin = 60'000;
constexpr std::int64_t kNow = 10'000 * kMin;

Signal sig(const std::string& source, const std::string& kind, std::int64_t minutes_ago, std::optional<std::int64_t> seq = 1) {
	const std::int64_t at = kNow - minutes_ago * kMin;
	return Signal{seq, source, kind, source + ":" + kind, at, at};
}

StepState state_of(const StepsJudgment& j, StepId id) {
	return std::find_if(j.steps.begin(), j.steps.end(), [&](const StepView& s) { return s.id == id; })->state;
}

} // namespace

LAPILLI_TEST("8 ステップを id 昇順で持ち、シグナルは source:kind の形") {
	const std::regex form("^[a-z][a-z0-9-]*:[a-z0-9_-]+$");
	int expected = 1;
	for (const auto& step : steps()) {
		LAPILLI_CHECK_EQ(step.id, expected++);
		LAPILLI_CHECK(!step.signals.empty());
		for (const auto& s : step.signals) LAPILLI_CHECK(std::regex_match(s, form));
		LAPILLI_CHECK(step.stalled_after_minutes > 0);
	}
	LAPILLI_CHECK_EQ(expected, 9);
}

LAPILLI_TEST("シグナルが無ければ全部 no_signal、表に無いシグナルは無視") {
	const auto none = judge_steps(steps(), {}, kNow);
	LAPILLI_CHECK(!none.current_step);
	for (const auto& s : none.steps) LAPILLI_CHECK(s.state == StepState::NoSignal && !s.last_event);
	LAPILLI_CHECK(!judge_steps(steps(), {sig("cf", "discussion", 1)}, kNow).current_step);
}

LAPILLI_TEST("最新のシグナルのステップが current。時間内は active、超えた current は stalled、それ以外は idle") {
	const auto r = judge_steps(steps(), {sig("ig", "playtest-review", 3000, 1), sig("cf", "build", 2000, 2)}, kNow);
	LAPILLI_CHECK_EQ(*r.current_step, 5);
	LAPILLI_CHECK(state_of(r, 1) == StepState::Idle);
	LAPILLI_CHECK(state_of(r, 5) == StepState::Stalled);
	LAPILLI_CHECK(state_of(r, 2) == StepState::NoSignal);
}

LAPILLI_TEST("時間内なら current でなくても active、last_event はステップの中で最も新しいもの") {
	const auto r = judge_steps(steps(), {sig("ig", "playtest-review", 10, 1), sig("cf", "rating", 5, 2)}, kNow);
	LAPILLI_CHECK_EQ(*r.current_step, 2);
	LAPILLI_CHECK(state_of(r, 1) == StepState::Active);
	LAPILLI_CHECK(state_of(r, 2) == StepState::Active);
	const auto l = judge_steps(steps(), {sig("cf", "comment", 50, 3), sig("cf", "rating", 20, 4)}, kNow);
	LAPILLI_CHECK_EQ(l.steps[1].last_event->kind, std::string("rating"));
	LAPILLI_CHECK_EQ(*l.steps[1].last_event->seq, std::int64_t{4});
}

LAPILLI_TEST("同じ記録が 2 つのステップにあれば後が current、同時刻なら seq の大きい方、未来でも active") {
	const auto r = judge_steps(steps(), {sig("di", "improvement_proposal", 1, 9)}, kNow);
	LAPILLI_CHECK_EQ(*r.current_step, 4);
	LAPILLI_CHECK(state_of(r, 3) == StepState::Active);
	LAPILLI_CHECK(state_of(r, 4) == StepState::Active);
	LAPILLI_CHECK_EQ(*judge_steps(steps(), {sig("cf", "build", 5, 8), sig("ig", "playtest-review", 5, 7)}, kNow).current_step, 5);
	LAPILLI_CHECK(state_of(judge_steps(steps(), {sig("ig", "playtest-review", -30)}, kNow), 1) == StepState::Active);
	//seq の無い記録は同時刻の seq 付きより古い
	LAPILLI_CHECK_EQ(*judge_steps(steps(), {sig("ig", "playtest-review", 5, 1), sig("cf", "build", 5, std::nullopt)}, kNow).current_step, 1);
}

LAPILLI_TEST("読めなかったときは unknown で、no_signal にしない") {
	const auto r = unknown_steps(steps());
	LAPILLI_CHECK(!r.current_step);
	LAPILLI_CHECK_EQ(r.steps.size(), std::size_t{8});
	for (const auto& s : r.steps) LAPILLI_CHECK(s.state == StepState::Unknown);
}

LAPILLI_TEST("受付台帳の記録はどの status でもステップ 8") {
	const MergeReturnFact any{"disabled", "0123456789abcdef0123", "main", std::string("not enabled"), 200};
	const MergeReturnFact queued{"queued", "0123456789abcdef0123", "main", std::nullopt, 100};
	const auto signals = merge_return_signals(any, queued);
	LAPILLI_CHECK_EQ(signals.size(), std::size_t{2});
	LAPILLI_CHECK(!signals[0].seq);
	LAPILLI_CHECK_EQ(signals[0].source, std::string("merge-return"));
	LAPILLI_CHECK_EQ(signals[0].kind, std::string("observed"));
	LAPILLI_CHECK_EQ(signals[0].received_at, std::int64_t{200});
	LAPILLI_CHECK_EQ(signals[1].kind, std::string("queued"));
	LAPILLI_CHECK_EQ(signals[0].summary, std::string("disabled 0123456789ab (main): not enabled"));
	LAPILLI_CHECK_EQ(signals[1].summary, std::string("queued 0123456789ab (main)"));
	const auto judged = judge_steps(steps(), signals, 300);
	LAPILLI_CHECK_EQ(*judged.current_step, 8);
	LAPILLI_CHECK(state_of(judged, 8) == StepState::Active);
	LAPILLI_CHECK(state_of(judged, 7) == StepState::NoSignal);
	LAPILLI_CHECK(merge_return_signals(std::nullopt, std::nullopt).empty());
}

LAPILLI_TEST("プロジェクトコードの照合: 完全一致、大小違いが 1 件に決まるとき、決まらないとき") {
	const std::vector<ProjectCodeCandidate> reg{{"ICE", "ICE"}, {"Mn", "Manus"}, {"MN", "MakaiNui"}};
	LAPILLI_CHECK_EQ(*resolve_gen5_project_code("ICE", reg), std::string("ICE"));
	LAPILLI_CHECK_EQ(*resolve_gen5_project_code("ice", reg), std::string("ICE"));
	LAPILLI_CHECK(!resolve_gen5_project_code("mn", reg));
	LAPILLI_CHECK_EQ(*resolve_gen5_project_code("Mn", reg), std::string("Mn"));
	LAPILLI_CHECK(!resolve_gen5_project_code("nope", reg));
	//プロジェクト名でも寄せる
	LAPILLI_CHECK_EQ(*resolve_gen5_project_code("manus", reg), std::string("Mn"));
	auto aliases = event_project_aliases("ICE", {"ice", "ICE", "mn", "other"}, reg);
	std::sort(aliases.begin(), aliases.end());
	LAPILLI_CHECK(aliases == (std::vector<std::string>{"ICE", "ice"}));
	LAPILLI_CHECK(event_project_aliases("Mn", {"mn", "Mn"}, reg) == (std::vector<std::string>{"Mn"}));
}

LAPILLI_TEST("サービス: Excubitor の状態を写し、catalog に無いものは not_registered") {
	LAPILLI_CHECK(gen5_service_state("running") == ServiceState::Running);
	LAPILLI_CHECK(gen5_service_state("crashed") == ServiceState::Crashed);
	LAPILLI_CHECK(gen5_service_state("starting") == ServiceState::Unknown);
	const auto items = project_gen5_services(services(), {{"ingenium", "Ingenium", "stopped"}, {"unrelated", "x", "running"}});
	LAPILLI_CHECK_EQ(items.size(), services().size());
	for (std::size_t i = 0; i < items.size(); ++i) LAPILLI_CHECK_EQ(items[i].code, services()[i].code);
	LAPILLI_CHECK_EQ(*items[0].name, std::string("Ingenium"));
	LAPILLI_CHECK(items[0].state == ServiceState::Stopped);
	LAPILLI_CHECK(items[0].gen5_steps == (std::vector<StepId>{1, 2, 8}));
	const auto conflux = std::find_if(items.begin(), items.end(), [](const ServiceView& v) { return v.code == "conflux"; });
	LAPILLI_CHECK(!conflux->name);
	LAPILLI_CHECK(conflux->state == ServiceState::NotRegistered);
	LAPILLI_CHECK(conflux->gen5_steps == (std::vector<StepId>{5}));
}

LAPILLI_TEST("step_of_signal: 2 つのステップにあれば後のステップ、表に無い・段階と周回は無し") {
	LAPILLI_CHECK_EQ(*step_of_signal("ig", "feedback-stacked"), 2);
	LAPILLI_CHECK_EQ(*step_of_signal("di", "improvement_proposal"), 4);
	LAPILLI_CHECK_EQ(*step_of_signal("cf", "tide-closed"), 5);
	LAPILLI_CHECK_EQ(*step_of_signal("cc", "gen5-review-started"), 7);
	LAPILLI_CHECK_EQ(*step_of_signal("cc", "gen5-review-verdict"), 7);
	LAPILLI_CHECK_EQ(*step_of_signal("merge-return", "observed"), 8);
	LAPILLI_CHECK_EQ(*step_of_signal("cc", "gen5-replay-started"), 8);
	LAPILLI_CHECK(!step_of_signal("cc", "gen5-stage"));
	LAPILLI_CHECK(!step_of_signal("cc", "gen5-cycle"));
	LAPILLI_CHECK(!step_of_signal("cc", "request_queued"));
	for (const auto& step : steps()) {
		LAPILLI_CHECK(std::find(step.signals.begin(), step.signals.end(), "cc:gen5-stage") == step.signals.end());
		LAPILLI_CHECK(std::find(step.signals.begin(), step.signals.end(), "cc:gen5-cycle") == step.signals.end());
	}
}

LAPILLI_TEST("judge_cycle: 最後の cc:gen5-cycle の番号と時刻。無い・読めなければ無し") {
	LAPILLI_CHECK(!judge_cycle({sig("ig", "playtest-review", 1)}));
	Signal cycle = sig("cc", "gen5-cycle", 5, 9);
	cycle.summary = "周回 3 を開始 (8→1)";
	const auto view = judge_cycle({cycle});
	LAPILLI_CHECK_EQ(view->number, 3);
	LAPILLI_CHECK_EQ(view->started_at, kNow - 5 * kMin);
	Signal broken = sig("cc", "gen5-cycle", 5);
	broken.summary = "壊れた";
	LAPILLI_CHECK(!judge_cycle({broken}));
}
