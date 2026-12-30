// Domain: daily-goal-run
// 止まる条件と締切 (TS 版 src/daily-goal-run/{finish,day-close}.ts)。締切停止 → まとめ → Memoria への記載 → チャンネルへの投稿。
#include "daily_goals/service.hpp"

#include "daily_goals/texts.hpp"

#include <algorithm>

namespace concordia::daily_goals {

namespace {

constexpr std::int64_t kJournalRetryMs = 5 * 60'000;	//Memoria が止まっている間に毎分たたかない

bool settled(const std::string& state) { return state == "written" || state == "unwritten" || state == "unknown" || state == "skipped"; }

} // namespace

bool Service::finish(const Goal& goal, const std::string& status, const std::string& reason, const std::optional<std::string>& by, std::int64_t now) {
	if (!goals.finish(goal.id, status, reason, by, now)) return false;
	const std::string label = status == "achieved" ? "達成" : status == "stopped" ? "停止" : "締切";
	touch(goal.id, label + ": " + (by ? "<@" + *by + "> が停止しました" : "止まる条件を照合しました"));
	return true;
}

Goal Service::stop_by_human(const std::string& goal_id, const Actor& actor, std::int64_t now) {
	const auto goal = goals.find(goal_id);
	if (!goal) throw GoalConflict("デイリーゴールが見つかりません。", "not_found");
	if (!actor.human() || (actor.user_id != goal->confirmed_by.user_id && !actor.can(staff::StaffCapability::session_control))) {
		throw GoalConflict("停止できるのは登録した本人か管理職以上です。", "forbidden");
	}
	if (!goal->active()) throw GoalConflict("このゴールは既に " + goal->status + " です。", "not_running");
	if (!finish(*goal, "stopped", "human_stop", actor.user_id, now)) throw GoalConflict("このゴールは既に終了しています。", "not_running");
	return goals.find(goal_id).value();
}

//最後の証跡を集め、受入条件ごとの到達のうち今も実在する物を残してから止める。証跡が集まらなくても止める
bool Service::stop_by_deadline(const Goal& goal, std::int64_t now) {
	std::optional<GitLog> git;
	if (ports_.delegate && !goal.session_id && !(git = read_git(goal.id + ":deadline", goal, goal.confirmed_at))) return false;
	Checkpoint checkpoint;
	checkpoint.goal_id = goal.id;
	checkpoint.at = now;
	checkpoint.kind = "deadline";
	checkpoint.decision = "deadline";
	checkpoint.evidence = collect(goal, "deadline evidence", git ? &*git : nullptr);
	Json progress = Json::object();
	std::size_t reached = 0;
	for (const auto& item : goal.acceptance) {
		auto refs = goal.refs_of(item);
		std::erase_if(refs, [&](const std::string& ref) { return !checkpoint.evidence.has(ref); });
		if (!refs.empty()) ++reached;
		progress[item] = refs;
	}
	goals.set_progress(goal.id, progress, now);
	checkpoint.id = clock_.new_uuid();
	goals.add_checkpoint(checkpoint);
	if (finish(goal, "deadline", "deadline", std::nullopt, now)) {
		touch(goal.id, "締切: 受入条件 " + std::to_string(goal.acceptance.size()) + " 件中 " + std::to_string(reached) + " 件に到達の証跡があります");
	}
	return true;
}

void Service::close_due_days(std::int64_t now) {
	const std::lock_guard lock(close_mutex_);
	for (const auto& goal : goals.active()) days.ensure(goal.date, now);
	for (const auto& date : drafts.open_dates()) days.ensure(date, now);
	for (const auto& day : days.unfinished()) {
		try {
			advance_day(day.business_date, now);
		} catch (const std::exception& error) {
			log("day close failed date=" + day.business_date + ": " + error.what());
		}
	}
}

void Service::advance_day(const std::string& date, std::int64_t now) {
	if (!is_past_deadline(date, now, ports_.config().boundary)) return;
	days.advance_close(date, "none", "stopping", now);
	if (days.find(date).value().close_state == "stopping") {
		bool waiting = false;
		for (const auto& goal : goals.on_date(date)) waiting = (goal.active() && !stop_by_deadline(goal, now)) || waiting;
		//環境が git の記録を読み終えたら、次の見回りで続ける
		if (waiting) return;
		drafts.expire_on(date, now);
		days.save_summary(date, summarize(date), now);
	}
	const auto day = days.find(date).value();
	if (day.close_state == "summarized" || day.close_state == "journaled" || day.close_state == "posted") write_journal(day, now);
	//記載を 1 回試したら投稿する。書けていないことは投稿に出し、送り直しは続ける
	const auto after = days.find(date).value();
	if (after.close_state == "summarized" && settled(after.diary_state) && settled(after.note_state) && days.advance_close(date, "summarized", "journaled", now)) touch_summary(date);
}

std::optional<std::pair<std::string, std::string>> Service::summarize(const std::string& date) {
	std::vector<SummaryGoal> rows;
	for (const auto& goal : goals.on_date(date)) {
		SummaryGoal row{goal, {}, std::nullopt};
		const auto checkpoints = goals.checkpoints(goal.id);
		const auto last = std::find_if(checkpoints.rbegin(), checkpoints.rend(), [](const Checkpoint& cp) { return cp.kind != "skipped_waiting"; });
		if (last != checkpoints.rend()) row.evidence = last->evidence.items;
		const auto judged = std::find_if(checkpoints.rbegin(), checkpoints.rend(), [](const Checkpoint& cp) { return cp.kind == "judgment" || cp.kind == "judge_failed"; });
		if (judged != checkpoints.rend()) row.last_judgment = judged->judgment;
		rows.push_back(std::move(row));
	}
	const auto day = days.find(date);
	auto summary = day_summary(date, rows, drafts.unregistered_on(date), day && day->no_goal_at);
	return summary ? std::optional(std::pair(std::move(summary->title), std::move(summary->markdown))) : std::nullopt;
}

Day Service::resend_summary(const std::string& date, const Actor& actor, std::int64_t now) {
	if (!actor.human() || !actor.can(staff::StaffCapability::session_control)) throw GoalConflict("まとめの再送は管理職以上の本人操作でだけ行えます。", "forbidden");
	const std::lock_guard lock(close_mutex_);
	if (!days.reset_journal(date, now)) throw GoalConflict(date + " のまとめはまだ記載の段に達していません。", "not_ready");
	write_journal(days.find(date).value(), now);
	touch_summary(date);
	return days.find(date).value();
}

void Service::write_journal(const Day& day, std::int64_t now) {
	if (!day.summary_title || !day.summary_markdown || day.next_attempt_at > now) return;
	const bool diary = write_target(day, JournalTarget::diary, now);
	const bool note = write_target(day, JournalTarget::note, now);
	if (!diary && !note) return;
	const auto state = days.find(day.business_date).value().close_state;
	if (state == "journaled" || state == "posted") touch_summary(day.business_date);
}

//1 つの記載先。表を変えたら true
bool Service::write_target(const Day& day, JournalTarget target, std::int64_t now) {
	const auto& date = day.business_date;
	const auto& state = target == JournalTarget::diary ? day.diary_state : day.note_state;
	if (state == "written" || state == "skipped") return false;
	const auto failed = [&](const JournalResult& result) {
		days.journal_failed(date, target, result.kind == JournalResult::Kind::unknown ? "unknown" : "unwritten", result.error, now + kJournalRetryMs, now);
		log(std::string(target == JournalTarget::diary ? "diary" : "note") + " not written date=" + date + ": " + result.error);
		return true;
	};
	//前の結果が分からない日記は、書けているかを先に確かめる (ノートは同じ外部 ID なら前の物が返る)
	if (target == JournalTarget::diary && (state == "intent" || state == "unknown")) {
		const auto check = ports_.journal.check_diary(date);
		if (check.kind != JournalResult::Kind::ok) return failed(check);
		if (check.exists) {
			days.journal_written(date, target, check.url, std::nullopt, now);
			return true;
		}
	}
	if (!days.claim_journal(date, target, now)) return false;
	const auto& write = target == JournalTarget::diary ? ports_.journal.put_diary : ports_.journal.create_note;
	const auto result = write(date, *day.summary_title, *day.summary_markdown);
	if (result.kind != JournalResult::Kind::ok) return failed(result);
	days.journal_written(date, target, result.url, result.note_id, now);
	return true;
}

} // namespace concordia::daily_goals
