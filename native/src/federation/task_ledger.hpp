// Domain: federation
// 管制のタスク台帳 (SPEC-FED-TASK-ASSIGN の配線、TS 版 task-ledger.ts の写し)。
// 判断は task_policy の純関数に任せ、ここは行の置き場と、ランナーとのやり取り (フレームの組み立て) だけを持つ。
// - 管制は LLM を動かさない (CC-TASK-INV-01)
// - 答えはメモリの行から返す。行は save で DB にも残し (task_store.hpp)、管制が止まっても、次の起動でそこから続ける。TS 版はメモリだけ
//   待ちの行は待ち続け、貸し出した行は持ち主の物のまま、結果か期限を待つ。渡したかもしれない物を、もう一度渡すことはしない
// - 専用ランナー (org-dedicated) の申告は、管制が専用と登録した拠点のときだけ認める (CC-TASK-INV-06)
// - 断った (declined) ランナーには同じタスクを渡し直さない
// 糸の安全: 内部の鍵で守る。send は鍵を持ったまま呼ぶので、send から台帳を呼び返さない
#pragma once
#include "federation/protocol.hpp"
#include "federation/task_policy.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <set>

namespace concordia::federation {

struct SubmitTaskInput {
	std::string project;
	std::string provider;
	TaskDataClass data_class = TaskDataClass::Internal;
	bool untrusted_input = false;
	std::string brief;
	TaskStage stage = TaskStage::Review;	//精査を通ったら台帳が作業の段へ切り替える
	std::optional<TaskApproval> approval = std::nullopt;	//人が承認してから積むときの印。配るたびに付ける
	//積む側の記録の鍵 (<種類>:<ID>)。同じ鍵では二度積まず、前の行を返す。積む側が ID を控える前に止まっても、find で見つかる
	std::optional<std::string> origin = std::nullopt;
};

struct TaskVerdictView {
	std::string verdict;
	std::string reason;
	bool operator==(const TaskVerdictView&) const = default;
};
struct TaskResultView {
	std::string outcome;
	std::string summary;
	std::optional<std::string> result_url;
	std::optional<TaskUsage> usage;
	bool operator==(const TaskResultView&) const = default;
};

//API で見せる行。本文 (brief) は出さない
struct TaskView {
	std::string task_id;
	AssignmentState state = AssignmentState::Queued;
	TaskStage stage = TaskStage::Review;
	std::string project;
	std::string provider;
	TaskDataClass data_class = TaskDataClass::Internal;
	bool untrusted_input = false;
	std::optional<std::string> runner_id;	//貸出中だけ
	std::optional<std::int64_t> lease_expires_at;
	int attempts = 0;
	std::int64_t created_at = 0;
	std::optional<TaskVerdictView> verdict;
	std::optional<TaskResultView> result;
	bool result_unknown = false;	//渡した後に返事が途絶えた (state は needs-human、result の outcome は unknown)
	std::vector<std::string> declined_by;	//昇順
	std::optional<TaskApproval> approval;	//JSON にはカードの ID と範囲だけを出す
};

struct RunnerView {
	std::string runner_id;
	RunnerKind kind = RunnerKind::Personal;	//管制が読み替えた後
	RunnerKind declared_kind = RunnerKind::Personal;
	bool connected = false;
	int active = 0;
	int capacity = 0;
	std::vector<std::string> providers;
	std::vector<std::string> projects;
	std::vector<TaskContract> contracts;
	TaskDataClass data_class_max = TaskDataClass::Public;
};

//受け付けた結果 1 件 (使用量を残す側へ渡す。計画の §9)。再送された同じ結果は 2 度渡さない
struct FinishedAssignment {
	std::string assignment_id;
	std::string runner_id;
	std::string project;
	std::string provider;
	TaskContract contract = TaskContract::Subscription;
	TaskOutcome outcome = TaskOutcome::Done;
	std::optional<TaskUsage> usage;
};

//残す 1 行
struct LedgerTask {
	AssignmentRecord record;
	TaskStage stage = TaskStage::Review;
	std::string project;
	std::string provider;
	TaskDataClass data_class = TaskDataClass::Internal;
	bool untrusted_input = false;
	std::string brief;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::optional<TaskVerdictView> verdict;
	std::optional<TaskResultView> result;
	std::set<std::string> declined_by;
	std::optional<TaskApproval> approval;
	std::optional<std::string> origin;
	bool operator==(const LedgerTask&) const = default;
};

//終わった行を残す長さ
inline constexpr std::int64_t kTaskRetentionMs = 30LL * 24 * 3600 * 1000;

struct PendingReason {
	std::string runner_id;
	std::string reason;	//declined / eligible / RunnerIneligibleReason の名前
	bool operator==(const PendingReason&) const = default;
};

struct TaskLedgerDeps {
	//ランナーへフレームを送る。つながっていなければ false
	std::function<bool(const std::string& runner_id, const Frame& frame)> send;
	std::function<bool(const std::string& runner_id)> is_dedicated_runner;	//空なら専用ランナーは無い
	std::function<std::int64_t()> now;
	std::function<std::string(std::string_view prefix)> new_id;	//prefix は task / asg / req
	std::int64_t lease_ms = kTaskLeaseMs;
	//行を DB に残す・消す。全部残るか、例外で 1 つも残らないか。空ならメモリだけ
	std::function<void(const std::vector<const LedgerTask*>& tasks)> save = {};
	std::function<void(const std::vector<std::string>& task_ids)> forget = {};
	std::vector<LedgerTask> saved = {};	//前の起動の行 (登録順)
	std::function<void(const std::string&)> log = {};	//依頼文は渡さない
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。例外は observe_results と observe_changes で、動き出す前に 1 度だけ置く。再入: 鍵の中で TaskLedgerDeps の関数を呼ぶので、そこから呼び返さない。observer は鍵を外してから呼ぶ
class TaskLedger {
public:
	explicit TaskLedger(TaskLedgerDeps deps);
	//結果を受け付けるたびに、鍵を放してから呼ぶ。動き出す前に 1 度だけ置く
	void observe_results(std::function<void(const FinishedAssignment&)> observer) { observer_ = std::move(observer); }

	//行が変わるたびに、鍵を放してから呼ぶ。中身は get で読む。動き出す前に 1 度だけ置く
	void observe_changes(std::function<void(const std::string& task_id)> observer) { change_observer_ = std::move(observer); }

	//残せなければ例外 (積まない)
	TaskView submit(const SubmitTaskInput& input);
	//誰も手を付けていない待ちのタスクを台帳から外す。外したら true。外せるのは、1 度も貸し出していない物と、送れなかった物と、最後に受けた相手が断った物だけ
	//(期限が切れた物は待ちへ戻さず、人へ返す。作業が始まっているかもしれないので外さない)
	bool withdraw(const std::string& task_id);
	std::optional<TaskView> get(const std::string& task_id) const;
	std::optional<TaskView> find(const std::string& origin) const;
	std::vector<TaskView> list() const;
	std::vector<RunnerView> runners() const;
	//待ち行列にある間、ランナーごとに配れない理由 (配布の判断と同じ純関数を使う)
	std::vector<PendingReason> pending_reasons(const TaskView& task) const;

	//ランナーから届いたタスクのフレーム (claim / heartbeat / verdict / result)。それ以外は無視する
	void handle_frame(const std::string& runner_id, const Frame& frame);
	//接続が切れた。貸出は期限まで残す (再接続して延長できる)
	void detach(const std::string& runner_id);
	//期限切れの貸出を人へ返し、配れるものを配る
	void tick();

	static bool is_runner_frame(const Frame& frame);

private:
	struct TaskRow : LedgerTask {
		std::uint64_t order = 0;	//同じ時刻の並びを登録順に保つ
		std::optional<std::int64_t> sent_at;	//今の貸出を送った時刻。相手が一度でも延ばしたら空
	};
	struct RunnerRow {
		std::string runner_id;
		RunnerKind declared_kind = RunnerKind::Personal;
		bool connected = true;
		int free = 0;	//最後の claim で申告した空き (行き違いで配った分を引き、配るたびに減らす)
		std::vector<std::string> providers;
		std::vector<std::string> projects;
		std::vector<TaskContract> contracts;
		TaskDataClass data_class_max = TaskDataClass::Public;
		std::string last_claim_id;
	};

	int active_of(const std::string& runner_id) const;
	RunnerCapability capability_of(const RunnerRow& runner) const;
	static AssignableTask assignable_of(const TaskRow& row);
	static TaskView view_of(const TaskRow& row);
	RunnerView runner_view_of(const RunnerRow& runner) const;
	TaskView add(const SubmitTaskInput& input);
	bool take_back(const std::string& task_id);
	void erase(const std::string& task_id);
	void dispatch();
	//残せたら true。残せなければ記録して false (呼ぶ側が行を戻す)
	bool keep(const std::vector<TaskRow*>& rows);
	void prune(std::int64_t now);
	//鍵の中の仕事をして、鍵を放してから observer を呼ぶ
	template <class F>
	auto locked(F&& run);
	TaskRow* find_by_assignment(const std::string& assignment_id);
	//今の貸出が、expected と違う段のものか (受け付け済みの再送は含めない)
	bool wrong_stage(const std::string& assignment_id, TaskStage expected);
	void ack(const std::string& runner_id, const std::string& assignment_id, bool accepted, std::optional<std::string> reason);
	void settle(const std::string& runner_id, const std::string& assignment_id, const ResultInput& result, const std::function<void(TaskRow&)>& apply);
	void on_claim(const std::string& runner_id, const TaskClaimFrame& frame);
	void on_heartbeat(const std::string& runner_id, const TaskHeartbeatFrame& frame);
	void on_verdict(const std::string& runner_id, const TaskVerdictFrame& frame);
	void on_result(const std::string& runner_id, const TaskResultFrame& frame);

	TaskLedgerDeps deps_;
	mutable std::mutex mutex_;
	std::map<std::string, TaskRow> tasks_;
	std::map<std::string, std::string> origins_;	//origin → task_id
	std::map<std::string, RunnerRow> runners_;
	std::uint64_t next_order_ = 0;
	std::function<void(const FinishedAssignment&)> observer_;
	std::function<void(const std::string&)> change_observer_;
	//鍵の中でためて、放してから observer に渡す
	std::vector<FinishedAssignment> finished_;
	std::set<std::string> changed_;
};

} // namespace concordia::federation
