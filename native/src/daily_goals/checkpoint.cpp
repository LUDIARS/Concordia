// Domain: daily-goal-run
// 1 時間ごとの確認 (TS 版 src/daily-goal-run/checkpoint.ts)。判定できなければ記録だけして、知らせも続き具合の変更もしない。
#include "daily_goals/service.hpp"

#include "daily_goals/texts.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_slice;

std::string missing_sources(const Evidence& evidence) {
	return evidence.unavailable.empty() ? "" : " (未取得: " + lapilli::text::js_join(evidence.unavailable, ", ") + ")";
}

} // namespace

Evidence Service::collect(const Goal& goal, const char* what) {
	try {
		return ports_.evidence(goal, goal.confirmed_at);
	} catch (const std::exception& error) {
		log(std::string(what) + " failed goal=" + goal.id + ": " + error.what());
		Evidence out;
		out.unavailable = {"evidence"};
		return out;
	}
}

void Service::run_due_checkpoints(std::int64_t now) {
	const auto minutes = ports_.config().checkpoint_minutes;
	for (const auto& goal : goals.active()) {
		const auto last = goals.last_checkpoint(goal.id, false);
		if (!is_checkpoint_due(goal, last ? std::optional(last->at) : std::nullopt, now, minutes)) continue;
		try {
			run_checkpoint(goal.id, now);
		} catch (const std::exception& error) {
			log("checkpoint failed goal=" + goal.id + ": " + error.what());
		}
	}
}

std::string Service::run_checkpoint(const std::string& goal_id, std::int64_t now) {
	const std::lock_guard lock(judging_mutex_);
	if (judging_.contains(goal_id)) return "waiting";
	const auto goal = goals.find(goal_id);
	if (!goal || !goal->active()) return "not_active";
	const auto previous = goals.last_checkpoint(goal_id, true);
	Judging judging{*goal, {}, {}};
	auto& checkpoint = judging.checkpoint;
	checkpoint.goal_id = goal_id;
	checkpoint.at = now;
	checkpoint.decision = "go";
	checkpoint.evidence = collect(*goal, "evidence");
	checkpoint.progress = std::any_of(checkpoint.evidence.items.begin(), checkpoint.evidence.items.end(),
		[&](const EvidenceItem& item) { return !previous || !previous->evidence.has(item.key); });
	const auto deadline = deadline_of(goal->date, ports_.config().boundary);
	judging.input = {goal->goal_text, goal->acceptance, checkpoint.evidence, static_cast<double>(now - goal->confirmed_at) / 60'000, static_cast<double>(deadline - now) / 60'000};
	const auto outcome = settle(judging);
	if (outcome == "waiting") judging_.emplace(goal_id, std::move(judging));
	return outcome;
}

void Service::advance_checkpoints() {
	const std::lock_guard lock(judging_mutex_);
	std::erase_if(judging_, [this](const auto& item) {
		try {
			return settle(item.second) != "waiting";
		} catch (const std::exception& error) {
			log("checkpoint failed goal=" + item.first + ": " + error.what());
			return true;
		}
	});
}

//答えが来ていれば記録する。まだなら waiting
std::string Service::settle(const Judging& judging) {
	const auto& [goal, asked, input] = judging;
	const auto result = ports_.judge(goal.id + ":" + std::to_string(asked.at), input);
	if (!result) return "waiting";
	//判定を待つ間に止まっていれば何もしない
	const auto latest = goals.find(goal.id);
	if (!latest || !latest->active()) return "not_active";
	auto checkpoint = asked;
	checkpoint.id = clock_.new_uuid();
	const auto judgment = result->raw ? normalize_judgment(*result->raw, goal.acceptance, checkpoint.evidence) : std::nullopt;
	if (judgment) return judged(goal, *latest, std::move(checkpoint), *judgment, asked.at);
	const auto error = result->raw ? std::string("判定の結果を解釈できませんでした") : result->error;
	checkpoint.kind = "judge_failed";
	checkpoint.report = js_slice(error, 0, 500);
	goals.add_checkpoint(checkpoint);
	touch(goal.id, "確認: 判定できず (" + js_slice(error, 0, 80) + ")。通知せず、次の確認でまた試します");
	return "failed";
}

std::string Service::judged(const Goal& goal, const Goal& latest, Checkpoint checkpoint, const Judgment& judgment, std::int64_t now) {
	const auto reached = reached_by(goal.acceptance, judgment);
	const auto missing = missing_sources(checkpoint.evidence);
	goals.set_progress(goal.id, reached.progress, now);
	checkpoint.kind = "judgment";
	checkpoint.judgment = judgment;
	if (reached.reached) checkpoint.decision = "reached";
	goals.add_checkpoint(checkpoint);
	if (reached.reached) {
		touch(goal.id, "確認: 受入条件の全項目に到達の証跡があります" + missing);
		if (const auto current = goals.find(goal.id); current && current->active()) finish(*current, "achieved", "goal_reached", std::nullopt, now);
		return "reached";
	}
	touch(goal.id, "確認: " + std::string(verdict_label(judgment.verdict)) + " — " + js_slice(judgment.reason, 0, 120) + missing);
	alert_if_poor(goal, latest, judgment, now);
	return judgment.verdict;
}

void Service::alert_if_poor(const Goal& goal, const Goal& latest, const Judgment& judgment, std::int64_t now) {
	const AlertState state{latest.alert_streak_since, latest.alert_count};
	const auto decision = decide_alert(state, judgment.verdict, now);
	//続き具合を書けたときだけ知らせる。先に別の確認が書いていれば重ねない
	if (decision.next != state && !goals.set_alert_state(goal.id, state, decision.next, now)) return;
	if (!decision.kind) return;
	Alert alert;
	alert.id = clock_.new_uuid();
	alert.goal_id = goal.id;
	alert.at = now;
	alert.kind = *decision.kind;
	alert.verdict = judgment.verdict;
	alert.text = alert_text(latest, judgment, *decision.kind);
	alert.mention_user_id = goal.confirmed_by.user_id;
	alerts.add(alert);
	touch(goal.id, *decision.kind == "repeat" ? "不調が 3 時間続いたため、投稿者に再通知します" : "進み具合が芳しくないため、投稿者に通知します");
}

} // namespace concordia::daily_goals
