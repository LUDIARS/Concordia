// Domain: taskflow
// 棚卸しの動き (TS 版 src/taskflow/triage-runtime.ts・confirmation-application.ts・discord/actio-triage.ts の写し)。
//   - 毎日 JST 08:00 以降の最初の回に 1 回だけ、本社の紐付けの Actio の未着手を読んで分類し、記録・整理案・
//     確認チェックシートを保存する (読み取りは別の糸。HTTP の POST /run からも始められる)
//   - 閉じる整理案 (未達記録・重複) は人の判断を待つ。TS 版は Discord の質問カード (2 択) で聞いた。C++ 版は管制カード
//     (出所 actio-triage:<日付>、キーは整理案の ID、持ち主なし) にし、POST /v1/control/cards/:id/answer で答える
//     (計画の決定 39)。承認されたら対象を 1 件ずつ Actio で cancelled にし、読み戻して確かめる
//   - 確認チェックシートで選ばれた結果を 3 秒ごとに Actio へ書く (確認済み → done、問題あり → open のまま印を足す)
//   - 日次の知らせ (要約の 3 行・チェックシートの場所・API) と整理案の結果を Discord の報告チャンネル (discord_config の
//     houkoku_channel_id、TS 版と同じ) へ REST で 1 通ずつ出す
// LLM もセッションも起動しない。
#pragma once
#include "actio/binding.hpp"
#include "control_cards/repository.hpp"
#include "shared/periodic.hpp"
#include "taskflow/repository.hpp"

#include <lapilli/json.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace concordia::taskflow {

inline constexpr std::string_view kTriageCardSourcePrefix = "actio-triage:";
//TS 版 TRIAGE_QUESTION_OPTIONS
inline constexpr std::string_view kTriageApproveOption = "対象を cancelled にする";
inline constexpr std::string_view kTriageHoldOption = "保留する";

//Actio の口 (WorkflowClient を包む。テストで差し替える)
struct TriageClient {
	std::function<std::vector<TriageTask>(const actio::Binding&, const std::function<void()>& check)> list;
	std::function<std::string(const actio::Binding&, const TriageCancellation&, const std::string& marker)> cancel;
	std::function<std::string(const actio::Binding&, const TriageTarget&, const ConfirmationDecision&, const std::function<bool()>& owns_work)> record;
};

struct TriageRuntimeOptions {
	TriageRepository* repository = nullptr;
	//紐付け (全部。本社のものだけを使う)
	std::function<std::vector<actio::Binding>()> bindings;
	TriageClient client;
	//棚卸しを動かすか (TS 版 canRun。C++ 版は CONCORDIA_ACTIO_TRIAGE=1)
	bool enabled = false;
	std::function<std::int64_t()> now;
	std::function<void(const std::string&)> warn;
	std::function<std::string()> new_id;
	//整理案のカード。無ければカードを作らない (判断は答えられない)
	control_cards::ControlCardRepository* cards = nullptr;
	//Discord の報告チャンネルへ 1 通送る (送れたら true)。無ければ知らせない
	std::function<bool(const std::string& channel_id, const std::string& content)> post;
	std::function<std::optional<std::string>()> channel_id;
	//公開ホストの https://<host> (確認チェックシートの場所の案内。無ければローカルの道を案内する)
	std::optional<std::string> web_base;
	//1 つの紐付けの持ち時間 (テスト用)
	std::chrono::milliseconds budget = kProjectBudget;
};

//TS 版 confirmationChecksheetNotice
std::string confirmation_checksheet_notice(const std::string& date, const std::optional<std::string>& web_base);
//JST の "YYYY-MM-DDTHH:MM" (TS 版 jstMinute)
std::string jst_minute(std::int64_t epoch_ms);

enum class AnswerOutcome { decided, not_found, already_decided, invalid_option };

//Thread-safety: thread-safe (口・見回りの糸から呼べる)。例外は start と stop で、持ち主の 1 本の糸から呼ぶ。再入: TriageRuntimeOptions の関数は鍵を持ったまま呼ぶことがあるので、そこから呼び返さない
class TriageRuntime {
public:
	explicit TriageRuntime(TriageRuntimeOptions options);
	~TriageRuntime();
	TriageRuntime(const TriageRuntime&) = delete;
	TriageRuntime& operator=(const TriageRuntime&) = delete;

	[[nodiscard]] bool enabled() const { return options_.enabled; }

	//その日の棚卸しを始める (既に予約済みなら何もしない)。動かさない拠点なら nullopt。日付 (JST) を返す
	std::optional<std::string> run();
	//記録 (TS 版 read)。無ければ nullopt
	std::optional<lapilli::Json> read(const std::optional<std::string>& date);
	//確認チェックシートの 1 日分 (TS 版 checksheet)。無ければ nullopt
	std::optional<lapilli::Json> checksheet(const std::optional<std::string>& date);
	std::optional<lapilli::Json> confirmation_page(const std::string& date, std::int64_t project, std::int64_t page);
	std::optional<std::int64_t> submit_confirmations(const std::string& date, std::int64_t project,
		const std::vector<ConfirmationSelection>& selections, const std::string& actor);
	//整理案のカードへの答え。answer は 2 択の文
	AnswerOutcome answer(const control_cards::ControlCard& card, const std::string& answer, const std::string& actor);

	//定期の 1 回分 (テストから呼ぶ)
	void tick();	//08:00 以降なら run、承認された整理案の適用、カードの合わせ
	void process_approvals();
	void reconcile_cards();
	void process_confirmations();
	void deliver();
	//読み取りの糸が終わるまで待つ (テスト用)
	void wait_scan();

	//定期の糸 (30 秒・3 秒・Discord 30 秒) を始める / 止める
	void start();
	void stop();

private:
	std::vector<actio::Binding> head_office_bindings() const;
	bool owns_work() const;
	void apply(const StoredProposal& proposal);
	std::set<std::string> active_confirmations();
	void warn(const std::string& message) const;

	TriageRuntimeOptions options_;
	std::atomic<bool> stopped_{false};
	std::atomic<bool> scanning_{false};
	std::atomic<bool> applying_{false};
	std::mutex scan_mutex_;
	std::thread scan_thread_;
	std::mutex approvals_mutex_;
	std::mutex confirmations_mutex_;
	std::mutex deliver_mutex_;
	std::mutex cards_mutex_;
	std::mutex active_mutex_;
	std::set<std::string> active_;
	std::unique_ptr<shared::Periodic> scheduler_;
	std::unique_ptr<shared::Periodic> checksheet_worker_;
	std::unique_ptr<shared::Periodic> discord_;
};

} // namespace concordia::taskflow
