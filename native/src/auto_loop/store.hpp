// Domain: auto-loop
// オートループの表 (TS 版 src/auto-loop/repository.ts の写しと、C++ 版で足した auto_loop_asks)。
//   - auto_loop_projects・_categories・_modes・_days・_tasks・_activity・_delivery は TS 版と同じ形。TS 版と同じ段の名前を使うので、TS 版の行もそのまま数えられる
//   - runId は渡した作業の印。"reserve:<uuid>" は積む前の確保、"federation:<タスク ID>" は連合の台帳のタスク
//   - auto_loop_asks (C++ 版だけ) は、人に聞くことと、その返事。TS 版は質問カード (discord_pending_questions) と Actio の追記に残していた
//     1 つの承認は、聞いたときの中身 (version) の作業を 1 度渡すことだけに効く
// Thread-safety: thread-safe (org::Store が守る)。続けて行う読み書きは 1 つのトランザクションの中。
#pragma once
#include "auto_loop/gate.hpp"
#include "auto_loop/policy.hpp"
#include "federation/protocol.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::auto_loop {

using org::Json;

inline constexpr std::string_view kFederationRun = "federation:";
inline constexpr std::string_view kReservedRun = "reserve:";

void ensure_schema(lapilli::sqlite::Database& db);
const std::vector<std::string>& integer_columns();

struct LoopTask {
	std::string reference;
	std::string project;
	std::string title;
	std::string version;
	std::string phase;
	std::string detail;
	std::optional<std::string> run_id;
	std::optional<std::string> category;
};

struct Ask {
	enum class State {
		Queued,	//カードの空きを待っている
		Waiting,	//カードを出している
		Approved,
		Declined,
		Withdrawn,	//聞くまでもなくなった (中身が変わった・作業が閉じた・切り替えが切)
	};
	std::string id;	//管制カードの source_key
	std::string card_id;	//管制カードの ID。出す前から決めておく
	std::string reference;
	std::string project;
	std::string title;
	std::string version;
	ApprovalScope scope = ApprovalScope::Other;
	std::string basis;
	std::string reason;
	State state = State::Queued;
	std::int64_t created_at = 0;
	std::optional<std::string> answer;
	std::optional<std::string> answered_by;
	std::optional<std::int64_t> answered_at;
	std::optional<std::string> used_run_id;
};
std::string_view name_of(Ask::State value);

struct ReportLine {
	std::string project;
	std::string reference;
	std::string title;
	std::string phase;
	std::string detail;
};
struct Delivery {
	std::string channel_id;
	std::int64_t started_at = 0;
	std::optional<std::string> message_id;
};

class Store {
public:
	Store(lapilli::sqlite::Database db, org::Clock clock) : store_(std::move(db), integer_columns()), clock_(std::move(clock)) {}
	[[nodiscard]] const org::Clock& clock() const { return clock_; }

	// ---- 切り替え ----
	struct Scope {
		Labels projects;
		Labels categories;
		bool stampede = false;
		[[nodiscard]] bool any() const { return stampede || !projects.empty() || !categories.empty(); }
		[[nodiscard]] bool covers(const std::string& project, const std::optional<std::string>& category) const { return stampede || is_target(project, category, projects, categories); }
	};
	Scope scope();
	void set_project(const std::string& code, bool enabled);
	void set_category(const std::string& label, bool enabled);
	void set_stampede(bool enabled);

	//ほかの機能が受け持っている作業の参照。二重に渡さないために選ばない (依頼窓口・起動の提案・ナレッジフローと、TS 版の委託が結んだ物)
	Labels claimed();

	// ---- 作業 ----
	std::optional<LoopTask> task(const std::string& reference);
	//phases が空なら全部
	std::vector<LoopTask> tasks(const std::vector<std::string>& phases = {});
	std::int64_t slots_used();
	//点検の結果を残す (渡した作業の行は変えない)
	void record(const Candidate& task, const std::string& version, const std::string& phase, const std::string& detail);
	//枠と切り替えを確かめて確保する。確保できなければ nullopt。limit は枠の上限
	std::optional<std::string> reserve(const Candidate& task, const std::string& version, std::int64_t limit, const std::optional<Ask>& approval);
	//確保した作業に台帳のタスクを結ぶ
	void attach(const std::string& run_id, const std::string& task_id);
	//渡した作業の段を進める。段が from のときだけ
	bool advance(const LoopTask& row, const std::string& phase, const std::string& detail);
	//渡すのを取り消して、点検の済んだ所へ戻す (承認も使う前に戻す)
	void release(const std::string& run_id);
	//渡す前の作業の行を消す (点検からやり直す)
	void forget(const std::string& reference);

	// ---- 人に聞くこと ----
	//聞くことを足し、作業を「カード待ち」にする。渡した作業なら、渡した印も外す
	Ask ask(const Candidate& task, const std::string& version, const Verdict& verdict);
	std::vector<Ask> asks(Ask::State state);	//古い順
	std::optional<Ask> find_ask_by_card(const std::string& card_id);
	std::optional<Ask> live_ask(const std::string& reference);	//Queued か Waiting
	//使う前の承認
	std::optional<Ask> approval(const std::string& reference, const std::string& version);
	//中身が変わっても人に聞き直す元になる件: まだ使っていない承認か、渡したことのある作業について聞いた件
	std::optional<Ask> earlier_say(const std::string& reference);
	//渡したことのある作業の、まだ使っていない承認 (古い順)。受け手が着手の印を付けていても渡す
	std::vector<Ask> ready_again();
	//渡した作業に使った承認
	std::optional<Ask> used_approval(const std::string& run_id);
	//待ちが limit 件より少なければ、カードを出す番にする
	bool begin_waiting(const std::string& id, std::int64_t limit);
	//出している間だけ決まる。決まれば true
	bool decide(const std::string& id, bool approved, const std::string& answer, const std::string& actor);
	//聞くのをやめる。then は作業の段 (空なら行を消して点検からやり直す)
	void withdraw(const Ask& ask, const std::string& then, const std::string& detail);

	// ---- 日報 ----
	void register_day();
	std::vector<std::string> report_dates(const std::string& before);
	std::vector<ReportLine> report(const std::string& date);
	std::optional<Delivery> delivery(const std::string& key);
	bool reserve_delivery(const std::string& key, const std::string& channel_id);
	bool retry_delivery(const std::string& key, std::int64_t previous_start);
	void delivered(const std::string& key, const std::string& message_id);

private:
	void activity(org::Tx& tx, const ReportLine& line) const;
	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::auto_loop
