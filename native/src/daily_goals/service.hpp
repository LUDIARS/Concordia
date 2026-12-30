// Domain: daily-goal-run
// デイリーゴールの手順 (TS 版 src/daily-goal-run/{service,post-intake,checkpoint,finish,day-close,reminder}.ts。計画の決定 71、P9)。
//   - 投稿 (intake.cpp): 1 投稿 = 下書き 1 行。書式どおりなら AI を通さずに読み、足りなければ聞き返す。そろえば登録して見守る
//   - 確認 (checkpoint.cpp): 1 時間ごとに証跡を集めて 判定を 1 回だけ頼み、答えが来たらカードを直し、不調なら知らせを積む。セッションは起こさない
//   - 終わり (close.cpp): 止まるのは到達・人の停止・締切だけ。締切でまとめを作り、Memoria へ書き、チャンネルへ出す
//   - 外へ書く段は、先に「これから行う」を表に置く。結果が分からなければ確かめてから送り直す
//   - 頼んだ答えは待たない。読み取りは resume、判定は advance_checkpoints が続きを進める
//   - 考える仕事を環境に委託しているとき (Ports::delegate) は、答えまで長く待つことがある。待っている物は表に残し、上げ直しても続ける。
//     読み取りはその日の締切まで、判定は次の確認まで待ち、古い判定は捨てて新しい 1 つだけを頼む。git の記録は環境に読ませる
// Thread-safety: thread-safe。Memoria・git を待つので、受付の糸からは呼ばない
#pragma once
#include "daily_goals/ai.hpp"
#include "daily_goals/day.hpp"
#include "daily_goals/evidence.hpp"
#include "daily_goals/journal.hpp"
#include "daily_goals/reading.hpp"
#include "daily_goals/store.hpp"

#include <map>
#include <mutex>

namespace concordia::daily_goals {

struct Ports {
	std::function<std::optional<ExtractionResult>(const std::string& key, const std::string& text)> extract;	//まだなら nullopt
	std::function<std::optional<JudgeResult>(const std::string& key, const JudgeInput&)> judge;	//まだなら nullopt
	Journal journal;
	std::function<Evidence(const Goal&, std::int64_t since, const GitLog* git)> evidence;	//git は、環境に読ませた記録。無ければ手元で読む
	std::function<std::optional<ProjectTarget>(const std::string& name)> project;	//1 つに決まらなければ nullopt
	std::function<Config()> config;
	std::function<void(const std::string&)> log;
	thinking::Desk* delegate = nullptr;	//考える仕事を環境に委託しているなら、その口
};

//読み取りを頼んで、答えを待っている下書き
struct Reading {
	Draft draft;
	std::vector<std::string> parts;	//この読み取りで使う本文 (まだ下書きには書いていない)
	Actor actor;
	std::int64_t now = 0;	//投稿を受けた時刻
};

//投稿への返し方。waiting は答え待ちで、reading を resume に渡して続ける。thread は元の投稿のスレッドへ (無ければ呼ぶ側が作って attach_thread で知らせる)
struct IntakeResult {
	enum class Kind { ignored, reply, thread, waiting };
	Kind kind = Kind::ignored;
	std::string reply;
	std::string draft_id;
	std::optional<std::string> thread_id;
	std::optional<std::string> goal_id;
	std::optional<Reading> reading;	//waiting のとき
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
	//頼んだ読み取りの続き。まだなら、もう一度 waiting を返す
	IntakeResult resume(const Reading& reading);
	//委託しているとき: 待っている読み取りをやめる (同じ下書きを、新しい本文で読み直すとき)
	void abandon(const Reading& reading);
	//待っている間に人へ見せる文
	std::string waiting_reply(const Reading& reading);
	[[nodiscard]] bool delegated() const { return ports_.delegate != nullptr; }
	void attach_thread(const std::string& draft_id, const std::string& thread_id, std::int64_t now) { drafts.set_thread(draft_id, thread_id, now); }

	//---- 見回り。締切 → 確認 → 9 時の知らせの順
	void tick(std::int64_t now);
	//on_track・behind・stalled・reached・failed・not_active。答え待ちなら waiting で、続きは advance_checkpoints
	std::string run_checkpoint(const std::string& goal_id, std::int64_t now);

	//頼んだ判定を見に行き、来ていれば記録する
	void advance_checkpoints();
	//前の起動で答えを待っていた確認を続ける (委託しているときだけ)
	void restore_checkpoints();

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
	std::optional<ExtractionResult> extract(const Draft& draft, const std::vector<std::string>& parts, const std::string& text);
	Goal register_goal(const CompleteGoal& goal, const Permissions& permissions, const Draft& draft, const Actor& actor, std::int64_t now);

	void run_due_checkpoints(std::int64_t now);
	//判定を頼んで、答えを待っている確認
	struct Judging {
		Goal goal;
		Checkpoint checkpoint;
		JudgeInput input;
		bool collected = false;	//証跡がそろい、input ができている
		bool told = false;	//まだ確認できていないことを見せた
	};
	static std::string key_of(const Judging& judging);
	bool gather(Judging& judging);
	void drop(const Judging& judging);
	void tell_waiting(Judging& judging);
	std::string judge_failed(const Judging& judging, const std::string& error);
	std::string settle(Judging& judging);
	std::string judged(const Goal& goal, const Goal& latest, Checkpoint checkpoint, const Judgment& judgment, std::int64_t now);
	void alert_if_poor(const Goal& goal, const Goal& latest, const Judgment& judgment, std::int64_t now);
	Evidence collect(const Goal& goal, const char* what, const GitLog* git);
	//環境に git の記録を読ませる。まだなら nullopt
	std::optional<GitLog> read_git(const std::string& key, const Goal& goal, std::int64_t since);

	bool finish(const Goal& goal, const std::string& status, const std::string& reason, const std::optional<std::string>& by, std::int64_t now);
	//証跡がまだそろわなければ false
	bool stop_by_deadline(const Goal& goal, std::int64_t now);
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
	std::mutex judging_mutex_;
	std::map<std::string, Judging> judging_;	//ゴールごとに 1 つ。同じ確認で判定を 2 回頼まない (CC-DG-INV-02)
};

} // namespace concordia::daily_goals
