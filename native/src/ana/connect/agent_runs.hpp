// Domain: ana-engine
// エージェントに作業を頼む主題 agent.task.run を、管制のタスク台帳 (federation/task_ledger) に載せる内蔵の提供者 (W08)。
// 走行 (エージェントの起動・担当・終わり方) の正本は Nexus、配布の正本は台帳。ここが持つのは受付と結果の記録だけ。
//   - 受付は表 ana_agent_runs に残してから台帳へ渡す。渡した後に Cc が落ちた実行は「不明」になる (台帳の行は残って進むが、前の世代とは結び付けない)。
//     不明は CallFailure::unreachable で返し、失敗とも未受付とも言わない。勝手に出し直さない (人が確かめる)
//   - 業務の終わりにするのは、貸出の持ち主が届けた結果と精査の結論だけ。貸出の期限切れ・上限までの貸し直し・セッションの終了は
//     終わりにしない (上限まで貸し直した行は台帳では failed だが、誰も結果を届けていないので不明)
//   - 台帳に取消の口は無いので、宣言は cancel=none。進行中の Cancel は CANCEL_UNSUPPORTED、終わった後は already-terminal
//   - 依頼の本文は args に載せない。Cc が持つ文を ID とダイジェストで指し、brief の口で引く
// Thread-safety: thread-safe
#pragma once
#include "ana/contract/catalog.hpp"
#include "ana/services/provider.hpp"
#include "federation/task_ledger.hpp"
#include "nexus/intake.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

inline constexpr std::string_view kAgentService = "nexus";
inline constexpr std::string_view kAgentTaskRun = "agent.task.run";

//kick・(idem, attempt) は tenant と project の中で一意。result が入った行は変えない
inline constexpr const char* kAgentRunsSchema = R"SQL(
CREATE TABLE IF NOT EXISTS ana_agent_runs (
  execution    TEXT PRIMARY KEY,
  tenant       TEXT NOT NULL,
  project      TEXT NOT NULL,
  idem         TEXT NOT NULL,
  attempt      INTEGER NOT NULL,
  kick         TEXT NOT NULL,
  input_hash   TEXT NOT NULL,
  pin          TEXT NOT NULL,
  ledger_epoch TEXT NOT NULL,
  task_id      TEXT,
  ledger_mark  TEXT NOT NULL,
  status       TEXT NOT NULL,
  seq          INTEGER NOT NULL,
  effect       TEXT NOT NULL,
  accepted_at  INTEGER NOT NULL,
  started_at   INTEGER,
  observed_at  INTEGER NOT NULL,
  result       TEXT,
  summary      TEXT,
  result_url   TEXT,
  UNIQUE (tenant, project, kick),
  UNIQUE (tenant, project, idem, attempt)
);
CREATE INDEX IF NOT EXISTS ana_agent_runs_open ON ana_agent_runs(ledger_epoch) WHERE result IS NULL;
)SQL";

//提供者としての宣言
Json agent_runs_catalog();

struct AgentRunsDeps {
	federation::TaskLedger* ledger = nullptr;
	nexus::ObservationStore* observations = nullptr;	//空なら走行の写しは無い
	//依頼の本文 (Cc が持つ注入の素材)。無ければ nullopt
	std::function<std::optional<std::string>(const std::string& tenant, const std::string& project, const std::string& brief_id)> brief;
	std::function<std::int64_t()> now;	//空なら壁時計
	std::function<std::string(std::string_view prefix)> new_id;	//空なら "<prefix>-<uuid>"
};

//画面に出す 1 件。結果の文と URL は refs に載らないのでここで見せる
struct AgentRunView {
	Snapshot snapshot;
	std::optional<std::string> task_id;
	std::optional<std::string> unknown_reason;	//あれば「不明」。snapshot は最後に確かめた値
	std::optional<std::string> summary;
	std::optional<std::string> result_url;
};

//Nexus が報告した走行の写し。表示用で、実行の状態を変える根拠にしない
struct AgentSession {
	std::string site_id;
	std::string session_id;
	std::string provider;
	std::string state;	//active / idle / waiting / ended / archived / unknown
	std::string observed_at;
	bool stale = false;	//受けてから 15 分を過ぎた
	std::optional<std::string> pr_url;
};

class AgentRuns : public ProviderClient {
public:
	//表を作る。db はこの提供者だけで使う接続
	AgentRuns(lapilli::sqlite::Database db, AgentRunsDeps deps);

	CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override;
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) override;
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) override;
	//受付は台帳へ渡す前に SQLite に残るので、NOT_FOUND は受け付けていない証拠になる
	[[nodiscard]] bool durable_ledger() const override { return true; }

	//進行中の全件を台帳と照らして保存する。Cc が落ちると結び付けられなくなるので、照会を待たずに定期的に呼ぶ。変わった件数を返す
	std::size_t sync();
	std::optional<AgentRunView> view(const std::string& execution);
	std::vector<AgentSession> agent_sessions_for(const std::string& execution);

private:
	struct Row {
		std::string execution;
		std::string kick;
		std::int64_t attempt = 1;
		std::string input_hash;
		std::string pin;
		std::string ledger_epoch;
		std::optional<std::string> task_id;
		std::string ledger_mark;
		ExecStatus status = ExecStatus::accepted;
		std::int64_t seq = 1;
		Effect effect = Effect::none;
		std::int64_t accepted_at = 0;
		std::optional<std::int64_t> started_at;
		std::int64_t observed_at = 0;
		std::optional<Result> result;
		std::optional<std::string> summary;
		std::optional<std::string> result_url;
	};
	struct Found {
		Row row;
		std::optional<std::string> unknown;	//不明の理由
	};

	static Row read_row(const lapilli::sqlite::Statement& s);
	static Snapshot snapshot_of(const Row& row);
	static CallResult<ExecuteReply> reply_of(const Found& found);
	std::optional<Row> find(std::string_view where, const std::vector<std::string>& args);
	std::optional<Row> find_attempt(const Context& ctx, const std::string& idem, std::int64_t attempt);
	//行を台帳と照らし、変わっていれば保存する
	Found refresh(Row row);
	void save(const Row& row);
	std::expected<Found, CallFailure> locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution);
	std::optional<CallFailure> refuse_new(const ExecuteRequest& request, std::string& brief);
	CallResult<ExecuteReply> accept(const ExecuteRequest& request, std::string brief);

	std::mutex mutex_;	//db_ を守る。台帳を呼ぶときも持ったまま (台帳からここへは呼び返さない)
	lapilli::sqlite::Database db_;
	AgentRunsDeps deps_;
	Catalog catalog_;
	std::string epoch_;	//この台帳の世代。前の世代の行は、台帳に同じ ID があっても別物
};

} // namespace concordia::ana
