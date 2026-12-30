// Domain: daily-goal-run
// 1 時間ごとの確認 (TS 版 src/daily-goal-run/checkpoint.ts)。判定できなければ記録だけして、知らせも続き具合の変更もしない。
#include "daily_goals/service.hpp"

#include "daily_goals/texts.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_slice;

constexpr const char* kGitFeature = "daily_goal_git";
constexpr int kGitTimeoutMs = 30'000;
constexpr std::int64_t kGitWaitMs = 5 * 60'000;	//これより待つと、判定が次の確認に間に合わない
constexpr std::int64_t kTellWaitingMs = 5 * 60'000;

std::string missing_sources(const Evidence& evidence) {
	return evidence.unavailable.empty() ? "" : " (未取得: " + lapilli::text::js_join(evidence.unavailable, ", ") + ")";
}

} // namespace

Evidence Service::collect(const Goal& goal, const char* what, const GitLog* git) {
	try {
		return ports_.evidence(goal, goal.confirmed_at, git);
	} catch (const std::exception& error) {
		log(std::string(what) + " failed goal=" + goal.id + ": " + error.what());
		Evidence out;
		out.unavailable = {"evidence"};
		return out;
	}
}

//読めなければ「未取得」にするので、受ける環境が無いときも待たない
std::optional<GitLog> Service::read_git(const std::string& key, const Goal& goal, std::int64_t since) {
	thinking::ReadWork work;
	work.feature = kGitFeature;
	work.key = key;
	work.kind = "git-log";
	work.params = Json{{"repo", goal.repo_path}, {"since", since}};
	work.timeout_ms = kGitTimeoutMs;
	work.wait_ms = kGitWaitMs;
	const auto reply = ports_.delegate->read(work);
	if (!reply) return std::nullopt;
	const auto out = reply->ok() && reply->json ? org::text_of(*reply->json, "log") : std::nullopt;
	if (!out) log("git log is not available goal=" + goal.id + " (" + reply->reason + ")");
	return GitLog{out.has_value(), out.value_or("")};
}

void Service::run_due_checkpoints(std::int64_t now) {
	const auto config = ports_.config();
	for (const auto& goal : goals.active()) {
		const auto last = goals.last_checkpoint(goal.id, false);
		if (!is_checkpoint_due(goal, last ? std::optional(last->at) : std::nullopt, now, config.checkpoint_minutes)) continue;
		//締切の証跡を環境に読ませている間は、確認を始めない
		if (ports_.delegate && is_past_deadline(goal.date, now, config.boundary)) continue;
		try {
			run_checkpoint(goal.id, now);
		} catch (const std::exception& error) {
			log("checkpoint failed goal=" + goal.id + ": " + error.what());
		}
	}
}

std::string Service::key_of(const Judging& judging) { return judging.goal.id + ":" + std::to_string(judging.checkpoint.at); }

std::string Service::run_checkpoint(const std::string& goal_id, std::int64_t now) {
	const std::lock_guard lock(judging_mutex_);
	if (const auto waiting = judging_.find(goal_id); waiting != judging_.end()) {
		if (!ports_.delegate || now - waiting->second.checkpoint.at < ports_.config().checkpoint_minutes * 60'000) return "waiting";
		//次の確認の時刻になった。古い分は、確認できなかったとして終える
		drop(waiting->second);
		judge_failed(waiting->second, "時間内に確認できませんでした");
		judging_.erase(waiting);
	}
	const auto goal = goals.find(goal_id);
	if (!goal || !goal->active()) return "not_active";
	Judging judging{*goal, {}, {}};
	auto& checkpoint = judging.checkpoint;
	checkpoint.goal_id = goal_id;
	checkpoint.at = now;
	checkpoint.decision = "go";
	if (ports_.delegate) goals.keep_judging({goal_id, now, std::nullopt});
	const auto outcome = settle(judging);
	if (outcome == "waiting") judging_.emplace(goal_id, std::move(judging));
	else if (ports_.delegate) goals.forget_judging(goal_id);
	return outcome;
}

void Service::restore_checkpoints() {
	if (!ports_.delegate) return;
	const std::lock_guard lock(judging_mutex_);
	for (auto& kept : goals.judgings()) {
		const auto goal = goals.find(kept.goal_id);
		if (!goal || !goal->active() || judging_.contains(kept.goal_id)) {
			goals.forget_judging(kept.goal_id);
			continue;
		}
		Judging judging{*goal, {}, {}};
		judging.checkpoint.goal_id = kept.goal_id;
		judging.checkpoint.at = kept.at;
		judging.checkpoint.decision = "go";
		if (kept.evidence) {
			judging.checkpoint.evidence = std::move(*kept.evidence);
			judging.collected = true;
		}
		judging_.emplace(kept.goal_id, std::move(judging));
	}
}

void Service::advance_checkpoints() {
	const std::lock_guard lock(judging_mutex_);
	std::erase_if(judging_, [this](auto& item) {
		bool done = true;
		try {
			done = settle(item.second) != "waiting";
		} catch (const std::exception& error) {
			log("checkpoint failed goal=" + item.first + ": " + error.what());
		}
		if (done && ports_.delegate) goals.forget_judging(item.first);
		return done;
	});
}

//頼んだ仕事をやめる
void Service::drop(const Judging& judging) {
	ports_.delegate->cancel(kGitFeature, key_of(judging));
	ports_.delegate->cancel(kJudgeFeature, key_of(judging));
}

//判定に渡す物をそろえる。まだなら false
bool Service::gather(Judging& judging) {
	auto& [goal, checkpoint, input, collected, told] = judging;
	if (!collected) {
		std::optional<GitLog> git;
		//旧方式のゴールは、git を見ない
		if (ports_.delegate && !goal.session_id && !(git = read_git(key_of(judging), goal, goal.confirmed_at))) return false;
		checkpoint.evidence = collect(goal, "evidence", git ? &*git : nullptr);
		collected = true;
		if (ports_.delegate) goals.keep_judging({goal.id, checkpoint.at, checkpoint.evidence});
	}
	if (!input.goal_text.empty()) return true;
	const auto previous = goals.last_checkpoint(goal.id, true);
	checkpoint.progress = std::any_of(checkpoint.evidence.items.begin(), checkpoint.evidence.items.end(),
		[&](const EvidenceItem& item) { return !previous || !previous->evidence.has(item.key); });
	const auto deadline = deadline_of(goal.date, ports_.config().boundary);
	input = {goal.goal_text, goal.acceptance, checkpoint.evidence, static_cast<double>(checkpoint.at - goal.confirmed_at) / 60'000, static_cast<double>(deadline - checkpoint.at) / 60'000};
	return true;
}

//答えが来ていれば記録する。まだなら waiting
std::string Service::settle(Judging& judging) {
	if (ports_.delegate) {
		//長く待つ間に止まっていれば、頼んだ仕事もやめる
		const auto current = goals.find(judging.goal.id);
		if (!current || !current->active()) {
			drop(judging);
			return "not_active";
		}
	}
	const auto result = gather(judging) ? ports_.judge(key_of(judging), judging.input) : std::nullopt;
	if (!result) {
		if (ports_.delegate) tell_waiting(judging);
		return "waiting";
	}
	const auto& [goal, asked, input, collected, told] = judging;
	//判定を待つ間に止まっていれば何もしない
	const auto latest = goals.find(goal.id);
	if (!latest || !latest->active()) return "not_active";
	if (const auto judgment = result->raw ? normalize_judgment(*result->raw, goal.acceptance, asked.evidence) : std::nullopt) {
		auto checkpoint = asked;
		checkpoint.id = clock_.new_uuid();
		return judged(goal, *latest, std::move(checkpoint), *judgment, asked.at);
	}
	return judge_failed(judging, result->raw ? std::string("判定の結果を解釈できませんでした") : result->error);
}

//しばらく答えが無ければ、確認できていないことをカードに見せる。不調の知らせは出さない
void Service::tell_waiting(Judging& judging) {
	if (judging.told || clock_.now_ms() - judging.checkpoint.at < kTellWaitingMs) return;
	judging.told = true;
	auto notice = ports_.delegate->waiting_notice(kJudgeFeature, key_of(judging));
	if (notice.empty()) notice = "環境の PC が git の記録を読むのを待っています。";
	touch(judging.goal.id, "確認: まだ確認できていません。" + notice);
}

std::string Service::judge_failed(const Judging& judging, const std::string& error) {
	auto checkpoint = judging.checkpoint;
	checkpoint.id = clock_.new_uuid();
	checkpoint.kind = "judge_failed";
	checkpoint.report = js_slice(error, 0, 500);
	goals.add_checkpoint(checkpoint);
	touch(judging.goal.id, "確認: 判定できず (" + js_slice(error, 0, 80) + ")。通知せず、次の確認でまた試します");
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
