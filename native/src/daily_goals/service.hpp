// Domain: daily-goal-run
// デイリーゴールの手順 (TS 版 src/daily-goal-run/{service,post-intake,checkpoint,finish,day-close,reminder}.ts。計画の決定 71、P9)。
//   - 投稿 (intake.cpp): 1 投稿 = 下書き 1 行。書式どおりなら AI を通さずに読み、足りなければ聞き返す。そろえば登録して見守る
//   - 確認 (checkpoint.cpp): 1 時間ごとに証跡を集めて AI に 1 回だけ判定させ、カードを直し、不調なら知らせを積む。セッションは起こさない
//   - 終わり (close.cpp): 止まるのは到達・人の停止・締切だけ。締切でまとめを作り、Memoria へ書き、チャンネルへ出す
//   - 外へ書く段は、先に「これから行う」を表に置く。結果が分からなければ確かめてから送り直す
// Thread-safety: thread-safe。AI・Memoria・git を待つので、受付の糸からは呼ばない
#pragma once
#include "daily_goals/ai.hpp"
#include "daily_goals/day.hpp"
#include "daily_goals/journal.hpp"
#include "daily_goals/reading.hpp"
#include "daily_goals/store.hpp"

#include <mutex>
#include <set>

namespace concordia::daily_goals {

struct Ports {
	std::function<ExtractionResult(const std::string& text)> extract;
	std::function<JudgeResult(const JudgeInput&)> judge;
	Journal journal;
	std::function<Evidence(const Goal&, std::int64_t since)> evidence;
	std::function<std::optional<ProjectTarget>(const std::string& name)> project;	//1 つに決まらなければ nullopt
	std::function<Config()> config;
	std::function<void(const std::string&)> log;
};

//投稿への返し方。thread は元の投稿のスレッドへ (無ければ呼ぶ側が作って attach_thread で知らせる)
struct IntakeResult {
	enum class Kind { ignored, reply, thread };
	Kind kind = Kind::ignored;
	std::string reply;
	std::string draft_id;
	std::optional<std::string> thread_id;
	std::optional<std::string> goal_id;
};

//不調の知らせの届け先。スレッドが無ければカードへの返信
struct AlertTarget {
	std::optional<std::string> thread_id;
	std::optional<std::string> card_message_id;
};

std::string goal_card_id(const std::string& goal_id);
std::string reminder_card_id(const std::string& date);
std::string summary_card_id(const std::string& date);

class Service {
public:
	Service(org::Store& store, org::Clock clock, Ports ports)
		: goals(store), drafts(store), days(store), alerts(store), clock_(std::move(clock)), ports_(std::move(ports)) {}

	GoalStore goals;
	DraftStore drafts;
	DayStore days;
	AlertStore alerts;

	//---- 投稿 (intake.cpp)。同じ投稿は順に扱う
	IntakeResult post(const std::string& text, const std::string& message_id, const Actor& actor, std::int64_t now);
	IntakeResult edited(const std::string& text, const std::string& message_id, const Actor& actor, std::int64_t now);
	IntakeResult thread_reply(const std::string& thread_id, const std::string& text, const Actor& actor, std::int64_t now);
	void attach_thread(const std::string& draft_id, const std::string& thread_id, std::int64_t now) { drafts.set_thread(draft_id, thread_id, now); }

	//---- 見回り。締切 → 確認 → 9 時の知らせの順
	void tick(std::int64_t now);
	//on_track・behind・stalled・reached・failed・not_active
	std::string run_checkpoint(const std::string& goal_id, std::int64_t now);

	//---- 人の操作 (close.cpp)。断るときは GoalConflict
	Goal stop_by_human(const std::string& goal_id, const Actor& actor, std::int64_t now);
	Day resend_summary(const std::string& date, const Actor& actor, std::int64_t now);

	//---- 見る・届ける
	std::optional<Json> detail(const std::string& goal_id);	//{goal, checkpoints, timeline, card, alerts}
	Json day_detail(const std::string& date);	//{day, goals, drafts}
	std::optional<Json> card_message(const Card& card, std::int64_t now);	//中身が無ければ nullopt (届けない)
	void card_delivered(const std::string& card_id, std::int64_t revision, const std::string& channel_id, const std::string& message_id, std::int64_t now);
	std::optional<AlertTarget> alert_target(const Alert& alert);

private:
	void touch(const std::string& goal_id, const std::string& line);
	void log(const std::string& text) const;

	IntakeResult read(const Draft& draft, const std::vector<std::string>& parts, const Actor& actor, std::int64_t now);
	ExtractionResult extract(const std::vector<std::string>& parts, const std::string& text);
	Goal register_goal(const CompleteGoal& goal, const Permissions& permissions, const Draft& draft, const Actor& actor, std::int64_t now);

	void run_due_checkpoints(std::int64_t now);
	std::string check(const std::string& goal_id, std::int64_t now);
	std::string judged(const Goal& goal, const Goal& latest, Checkpoint checkpoint, const Judgment& judgment, std::int64_t now);
	void alert_if_poor(const Goal& goal, const Goal& latest, const Judgment& judgment, std::int64_t now);
	Evidence collect(const Goal& goal, const char* what);

	bool finish(const Goal& goal, const std::string& status, const std::string& reason, const std::optional<std::string>& by, std::int64_t now);
	void stop_by_deadline(const Goal& goal, std::int64_t now);
	void close_due_days(std::int64_t now);
	void advance_day(const std::string& date, std::int64_t now);
	std::optional<std::pair<std::string, std::string>> summarize(const std::string& date);
	void write_journal(const Day& day, std::int64_t now);
	bool write_target(const Day& day, JournalTarget target, std::int64_t now);
	void remind_if_due(std::int64_t now);
	void touch_summary(const std::string& date) { goals.touch_card(summary_card_id(date), "summary", date); }

	org::Clock clock_;
	Ports ports_;
	std::mutex intake_mutex_;	//読み直しを順にする
	std::mutex close_mutex_;	//見回りと人の再送を重ねない
	std::mutex running_mutex_;
	std::set<std::string> running_;	//確認中のゴール。同じ確認で判定を 2 回呼ばない (CC-DG-INV-02)
};

} // namespace concordia::daily_goals
