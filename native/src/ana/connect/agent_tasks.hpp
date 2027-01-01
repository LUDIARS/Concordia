// Domain: ana-engine
// @spec ワークフローの画面から本物の運営エンジンで動かす / 8. 外のエージェントに頼む段
// 外のエージェント (dots・duet・muse・grok・gemini) に文で仕事を 1 回だけ頼む主題 agent-task.request の、内蔵の提供者。
// 渡し方は指令ブリッジ (spec/feature/agent-instructions-bridge.md)。相手が取りに来て、受領と結果を返す。ここから相手へは何も送らない。
//   - 何を頼むかは定義の文だけが決める。仕事の種類ごとのコードは持たない
//   - 頼んでよい相手・プロジェクト・1 日の回数は設定が決める。外れた頼みは、指令を作らずに理由を返す
//   - 指令は表 ana_agent_tasks に残した鍵で 1 回だけ作る。落ちた後に出し直しても、2 つ目の指令はできない
//   - 誰も受け取らないまま期限が来た指令は閉じる (何も始まっていない)。受け取られた後に返事が無い物は、勝手に出し直さない
//   - 返事の文は指令の表だけが持つ。段には、どの返事かの名前 (execution) だけを返す。中身の正しさは確かめない
// Thread-safety: thread-safe
#pragma once
#include "ana/contract/catalog.hpp"
#include "ana/services/provider.hpp"
#include "cron/instructions.hpp"
#include "session_runs/contract.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::ana {

inline constexpr std::string_view kTaskService = "agent-instructions";
inline constexpr std::string_view kTaskRequest = "agent-task.request";
//この間に誰も受け取らなければ閉じる
inline constexpr std::int64_t kTaskReceiveMs = 12 * 3'600'000LL;
//頼んでからこの間に返事が無ければ閉じる。段の期限 (24 時間) より前に、こちらで決着させる
inline constexpr std::int64_t kTaskReplyMs = 23 * 3'600'000LL;

Json agent_tasks_catalog();
//頼みの文を指令にできない理由。できるなら空。1 行目が題、残りが本文になる
std::string agent_task_problem(const std::string& text);

struct AgentTaskRules {
	std::set<std::string> agents;	//頼んでよい相手
	std::int64_t max_per_day = 1;	//24 時間に作ってよい指令の数 (全部の相手を合わせて)
};
struct AgentTasksDeps {
	cron::Instructions* inbox = nullptr;
	AgentTaskRules rules;
	//その run を始めたのが持ち主か。持ち主の依頼だけを渡す
	std::function<bool(const std::string& run)> owner_started;
	//その働きかけが、どの実行のどの工程の何番目か。台帳に無ければ空
	std::function<std::optional<session_runs::WorkflowAttempt>(const std::string& kick)> place_of;
	//その働きかけを出した実行の定義にある、頼みの文。hash は文の SHA-256
	std::function<std::optional<std::string>(const std::string& kick, const std::string& hash)> text_of;
	std::function<std::int64_t()> now;
	std::function<std::string(std::string_view prefix)> new_id;
};
struct AgentTaskView {
	std::string text;	//様子
	std::string execution;
	bool replied = false;	//読める返事がある
};
struct AgentTaskReply {
	std::string run;
	std::string project;
	std::string agent;
	std::string title;
	std::string status;	//done・failed
	std::string at;
	std::string summary;
	Json detail;	//無ければ null
};

class AgentTasks : public ProviderClient {
public:
	//表を作る。db はこの提供者だけで使う接続
	AgentTasks(lapilli::sqlite::Database db, AgentTasksDeps deps);

	CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override;
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) override;
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) override;
	[[nodiscard]] bool durable_ledger() const override { return true; }

	[[nodiscard]] const AgentTaskRules& rules() const { return deps_.rules; }
	std::optional<AgentTaskView> view(const std::string& execution);
	//その実行で最後に返ってきた返事。無ければ空
	std::optional<AgentTaskView> last_reply(const std::string& tenant, const std::string& project, const std::string& run);
	//相手が返した文。無いか、もう消えていれば空
	std::optional<AgentTaskReply> reply(const std::string& execution);

private:
	struct Row {
		std::string execution;
		std::string project;
		std::string run;
		std::string kick;
		std::int64_t attempt = 1;
		std::string pin;
		std::string order;	//作る指令。作る前に残す
		std::optional<std::string> instruction;
		std::string mark;	//最後に見た指令の状態
		std::string note;	//人に見せる様子
		std::optional<std::string> cancel_id;
		ExecStatus status = ExecStatus::accepted;
		std::int64_t seq = 1;
		Effect effect = Effect::none;
		std::int64_t accepted_at = 0;
		std::optional<std::int64_t> started_at;
		std::int64_t observed_at = 0;
		std::optional<Result> result;
	};
	struct Order {
		Json body;	//{agent, title, body, params}
		std::string refused;	//設定が許さない理由。空なら作ってよい
		std::string failure = "not-allowed";
	};

	static Row read_row(const lapilli::sqlite::Statement& s);
	static Snapshot snapshot_of(const Row& row);
	static CallResult<ExecuteReply> reply_of(const Row& row);
	std::optional<Row> find(std::string_view where, const std::vector<std::string>& args);
	void save(const Row& row);
	void step(Row& row, const std::string& mark, std::string note) const;
	void conclude(Row& row, ExecStatus status, Effect effect, const std::string& name) const;
	Row refresh(Row row);
	std::optional<AgentTaskReply> read_reply(const Row& row);
	std::expected<Row, CallFailure> locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution);
	std::optional<CallFailure> refuse_new(const ExecuteRequest& request);
	std::expected<Order, CallFailure> order_of(const ExecuteRequest& request, const session_runs::WorkflowAttempt& place, const std::string& execution);
	CallResult<ExecuteReply> accept(const ExecuteRequest& request);

	std::mutex mutex_;	//db_ を守る。指令の表を呼ぶときも持ったまま (あちらからここへは呼び返さない)
	lapilli::sqlite::Database db_;
	AgentTasksDeps deps_;
	Catalog catalog_;
};

} // namespace concordia::ana
