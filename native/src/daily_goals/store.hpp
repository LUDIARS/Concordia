// Domain: daily-goal-run
// デイリーゴールの表の読み書き (TS 版 src/daily-goal-run/{repository,draft-repository,day-repository,alert-repository}.ts)。
// 表と、後から足した列・索引は TS 版と同じ形。状態の移り変わりは今の値を条件にした UPDATE で行い、変えられたかを返す。
// 外への書き込みは、claim_* で「これから送る」を先に置いてから行う (結果が分からなければ unknown のまま残る)。
// Thread-safety: thread-safe
#pragma once
#include "daily_goals/domain.hpp"
#include "daily_goals/judgment.hpp"
#include "org/store.hpp"

namespace concordia::daily_goals {

//表が無ければ作り、あれば足りない列だけを足す (TS 版の repository と同じ)
void ensure_schema(lapilli::sqlite::Database& db);
std::vector<std::string> integer_columns();

//書き込みの共通の口
class Table {
protected:
	explicit Table(org::Store& store) : store_(store) {}
	std::int64_t exec(const std::string& sql, const std::vector<Json>& params);	//変えた行数
	org::Store& store_;
};

class GoalStore : Table {
public:
	explicit GoalStore(org::Store& store) : Table(store) {}

	struct Created {
		Goal goal;
		bool created = false;
	};
	//同じ投稿からの 2 件目は作らず、前のゴールを返す (CC-DG-INV-02)。作ったゴールは見守り中になる
	Created create(const Goal& goal);
	std::optional<Goal> find(const std::string& id);
	std::vector<Goal> list(const std::optional<std::string>& date);	//新しい順に 100 件
	std::vector<Goal> active();	//見守り中 (古い順)
	std::vector<Goal> on_date(const std::string& date);	//登録の順
	void set_progress(const std::string& id, const Json& progress, std::int64_t now);
	//読んだときの値 (expected) から変わっていれば書かない
	bool set_alert_state(const std::string& id, const AlertState& expected, const AlertState& next, std::int64_t now);
	bool finish(const std::string& id, const std::string& status, const std::string& reason, const std::optional<std::string>& by, std::int64_t now);

	void add_checkpoint(const Checkpoint& checkpoint);
	std::vector<Checkpoint> checkpoints(const std::string& goal_id);
	//最後の確認。judged_only なら締切の記録を除く
	std::optional<Checkpoint> last_checkpoint(const std::string& goal_id, bool judged_only);
	//委託した判定の答えを待っている確認。管制が上げ直しても続けられるように残す。証跡は、集め終わるまで nullopt
	struct Judging {
		std::string goal_id;
		std::int64_t at = 0;
		std::optional<Evidence> evidence;
	};
	void keep_judging(const Judging& judging);
	void forget_judging(const std::string& goal_id);
	std::vector<Judging> judgings();
	void add_timeline(const std::string& goal_id, std::int64_t at, const std::string& text);
	std::vector<TimelineEntry> timeline(const std::string& goal_id);	//最後の 20 件 (古い順)

	//カードの版を上げる。無ければ作る
	void touch_card(const std::string& id, const std::string& kind, const std::string& ref_id);
	std::optional<Card> card(const std::string& id);
	std::vector<Card> pending_cards(std::int64_t now);
	std::vector<Card> unknown_cards();	//投稿したか分からない物
	bool claim_card(const std::string& id, const std::string& channel_id);
	void save_card(const std::string& id, std::int64_t revision, const std::string& channel_id, const std::string& message_id);
	void card_rejected(const std::string& id, const std::string& error, std::int64_t now);
	void card_unknown(const std::string& id, const std::string& error);

private:
	std::vector<Goal> goals(const std::string& where, const std::vector<Json>& params);
	std::vector<Card> cards(const std::string& where, const std::vector<Json>& params);
};

class DraftStore : Table {
public:
	explicit DraftStore(org::Store& store) : Table(store) {}

	//同じ投稿がもう一度届いたら、前の行を返す
	Draft create(const Draft& draft);
	std::optional<Draft> find(const std::string& id);
	std::optional<Draft> by_source(const std::string& message_id);
	std::optional<Draft> by_thread(const std::string& thread_id);
	std::vector<Draft> on_date(const std::string& business_date);
	std::vector<Draft> unregistered_on(const std::string& business_date);
	std::vector<std::string> open_dates();
	bool save_reading(const std::string& id, const std::vector<std::string>& parts, const std::optional<Extracted>& extracted, const std::vector<std::string>& missing, std::int64_t now);
	//読み取りを待つ間に本文を失わないよう、先に残す
	void save_parts(const std::string& id, const std::vector<std::string>& parts, std::int64_t now);
	void set_thread(const std::string& id, const std::string& thread_id, std::int64_t now);
	//委託した読み取りの答えを待っている投稿。parent_id はスレッドの中の投稿だけにある
	struct Waiting {
		std::string draft_id;
		std::string message_id;
		std::string channel_id;
		std::optional<std::string> parent_id;
		std::int64_t received_at = 0;
	};
	void keep_waiting(const Waiting& waiting);	//同じ下書きの前の物は置き換える
	void forget_waiting(const std::string& draft_id);
	std::vector<Waiting> waiting();	//受けた順
	bool mark_registered(const std::string& id, const std::string& goal_id, std::int64_t now);
	std::int64_t expire_on(const std::string& business_date, std::int64_t now);

private:
	std::vector<Draft> drafts(const std::string& where, const std::vector<Json>& params);
};

//記載先。diary は日記の節、note はノート
enum class JournalTarget { diary, note };

class DayStore : Table {
public:
	explicit DayStore(org::Store& store) : Table(store) {}

	Day ensure(const std::string& date, std::int64_t now);
	std::optional<Day> find(const std::string& date);
	std::vector<Day> unfinished();	//まとめか記載が終わっていない日
	bool record_no_goal(const std::string& date, const std::string& user_id, std::int64_t now);	//もう記録してあれば false
	bool claim_reminder(const std::string& date, std::int64_t now);
	void reminder_posted(const std::string& date, const std::string& message_id, std::int64_t now);
	bool advance_close(const std::string& date, const std::string& from, const std::string& to, std::int64_t now);
	//無ければ「記載しない日」にする
	bool save_summary(const std::string& date, const std::optional<std::pair<std::string, std::string>>& title_and_markdown, std::int64_t now);
	bool claim_journal(const std::string& date, JournalTarget target, std::int64_t now);
	void journal_written(const std::string& date, JournalTarget target, const std::optional<std::string>& url, const std::optional<std::string>& note_id, std::int64_t now);
	//state は unwritten (届かなかった) か unknown (結果が分からない)
	void journal_failed(const std::string& date, JournalTarget target, const std::string& state, const std::string& error, std::int64_t next_attempt_at, std::int64_t now);
	bool reset_journal(const std::string& date, std::int64_t now);
};

class AlertStore : Table {
public:
	explicit AlertStore(org::Store& store) : Table(store) {}

	void add(const Alert& alert);
	std::vector<Alert> by_goal(const std::string& goal_id);
	std::vector<Alert> pending(std::int64_t now);
	bool claim(const std::string& id);
	void sent(const std::string& id, const std::string& message_id);
	void rejected(const std::string& id, const std::string& error, std::int64_t now);
	void unknown(const std::string& id, const std::string& error);

private:
	std::vector<Alert> alerts(const std::string& where, const std::vector<Json>& params);
};

} // namespace concordia::daily_goals
