// Domain: ana-engine
// @spec ワークフローの画面から本物の運営エンジンで動かす / 5. 登録した仕事を頼む段
// 人が登録した仕事 (session_runs の台帳の操作) を 1 回だけ頼む主題 session-run.start の、内蔵の提供者。
// 予約・鍵・起動・実行権・結果の正本は session_runs::Ledger。ここが持つのは、どの kick がどの要求になったかだけ。
//   - 何を動かせるかは台帳の登録が決める。ここは登録の版とハッシュを名指しして渡し、断られたら理由を返す (近い物に読み替えない)
//   - 要求の鍵と世代は、台帳へ渡す前に表 ana_job_runs に残す。落ちた後は同じ鍵で出し直すので、2 つ目の要求はできない
//   - 台帳が unknown の間は「不明」(unreachable) で返す。人が台帳に結論を書くまで、失敗とも未着手とも言わない
//   - 頼みの文 (task) はハッシュで受け、定義から引いて渡す。前の答え (previous) はコミットで受け、同じ実行の仕事の物だけを、置き場所に替えて渡す
//   - 成功は「仕事が終わって片付いた」という意味で、成果物の検収ではない。見て決めるのは、後ろの人の段
// Thread-safety: thread-safe
#pragma once
#include "ana/contract/catalog.hpp"
#include "ana/services/provider.hpp"
#include "session_runs/ledger.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

inline constexpr std::string_view kJobService = "session-runs";
inline constexpr std::string_view kJobStart = "session-run.start";

Json job_runs_catalog();
//登録を、段に渡す値の組にしたもの (画面が選ばせる)。自動で進めてよい操作だけ。inputs は、その登録が受ける input の名前。textInputs は、そのうち長い文を入れてよい物
Json job_presets(session_runs::Ledger& ledger);
//台帳がその文を頼みとして受けない理由。受けるなら空。長さと字の決まりは台帳だけが持つ。long_text は、登録がその欄に長い文を許しているか
std::string task_problem(const std::string& text, bool long_text);

struct JobRunsDeps {
	session_runs::Ledger* ledger = nullptr;
	//その run を始めたのが持ち主か。台帳は持ち主の依頼だけを受ける
	std::function<bool(const std::string& run)> owner_started;
	//その働きかけが、どの実行のどの工程の何番目か。台帳に無ければ空
	std::function<std::optional<session_runs::WorkflowAttempt>(const std::string& kick)> place_of;
	//その働きかけを出した実行の定義にある、頼みの文。hash は文の SHA-256
	std::function<std::optional<std::string>(const std::string& kick, const std::string& hash)> text_of;
	std::function<std::int64_t()> now;
	std::function<std::string(std::string_view prefix)> new_id;
};
struct JobRunView {
	std::optional<std::string> request_id;
	std::string text;	//台帳の様子
	std::string answer;	//答えを置いた所 (<リポジトリ> <枝> <コミット>)。無ければ空
	Json kept;	//台帳に残っている答えの文の様子 (文は含まない)。無ければ null
	bool unknown = false;
};

class JobRuns : public ProviderClient {
public:
	//表を作る。db はこの提供者だけで使う接続
	JobRuns(lapilli::sqlite::Database db, JobRunsDeps deps);

	CallResult<DescribeReply> describe(const DescribeRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override;
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth& auth) override;
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth& auth) override;
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth& auth) override;
	[[nodiscard]] bool durable_ledger() const override { return true; }

	std::optional<JobRunView> view(const std::string& execution);
	//その実行が最後に頼んだ仕事。無ければ空
	std::optional<JobRunView> last_of(const std::string& tenant, const std::string& project, const std::string& run);

private:
	struct Row {
		std::string execution;
		std::string project;
		std::string kick;
		std::int64_t attempt = 1;
		std::string pin;
		std::string submission;	//台帳へ渡す本文。鍵と世代を含む
		session_runs::WorkflowAttempt place;	//本文とは別に渡す。受けたときの番号のまま変えない
		std::optional<std::string> request_id;
		std::string mark;	//最後に見た台帳の状態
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
	struct Found {
		Row row;
		std::optional<std::string> unknown;
	};

	static Row read_row(const lapilli::sqlite::Statement& s);
	static Snapshot snapshot_of(const Row& row);
	static CallResult<ExecuteReply> reply_of(const Found& found);
	std::optional<Row> find(std::string_view where, const std::vector<std::string>& args);
	//同じ実行の、成功した仕事が返した答えの置き場所。違えば空
	std::optional<std::string> answer_place(const std::string& run, const Context& ctx, const std::string& commit);
	JobRunView view_of(const Row& row);
	//台帳に渡す input。段に無くてよいのは previous だけ
	std::expected<Json, CallFailure> input_of(const ExecuteRequest& request, const session_runs::WorkflowAttempt& place);
	void save(const Row& row);
	void conclude(Row& row, ExecStatus status, Effect effect, const std::string& name, const std::string& answer = {}) const;
	Found refresh(Row row);
	std::expected<Found, CallFailure> locate(const Context& ctx, const Target& target, const std::optional<std::string>& execution);
	std::optional<CallFailure> refuse_new(const ExecuteRequest& request);
	CallResult<ExecuteReply> accept(const ExecuteRequest& request);

	std::mutex mutex_;	//db_ を守る。台帳を呼ぶときも持ったまま (台帳からここへは呼び返さない)
	lapilli::sqlite::Database db_;
	JobRunsDeps deps_;
	Catalog catalog_;
};

} // namespace concordia::ana
