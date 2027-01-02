// Domain: session-runs
// クラウドのセッションで 1 回だけ動かす台帳 (spec/feature/session-runs.md)。判断は catalog と claims の純関数、ここは表と取引と世代の控えを持つ。
//   session_run_ledger     いまの世代と通し番号、止まっているか (1 行)
//   session_run_targets    起動先。交換用の資格はハッシュだけ
//   session_run_workflows  人が登録したワークフローの版 (受けた本文のまま。変えない)
//   session_run_workflow_state  今の版・有効か・続けて失敗した数
//   session_run_requests   要求 1 件と、その鍵。鍵の値は持たない
//   session_run_answers    答えの文の写し。一覧で読み込まないように、別の表に置く
//   session_run_events     断ったこと・変わったことの記録
// どの書き込みも、DB の外の控え (EpochFile) と世代・番号を比べてから行う。合わなければ DB が戻されたとみなし、世代を上げて止まる。
// 起動口は呼ばない。呼ぶのは起動役 (Nexus) で、ここは 1 度だけ許す。
// Thread-safety: thread-safe。書き込みは 1 本ずつ (mutex と BEGIN IMMEDIATE)。DB か控えを使えなければ throw し、何も許さない
#pragma once
#include "org/store.hpp"
#include "session_runs/claims.hpp"
#include "session_runs/epoch.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::session_runs {

inline constexpr std::int64_t kKeepDetailMs = 30LL * 24 * 60 * 60 * 1000;

void ensure_schema(lapilli::sqlite::Database& db);

struct LedgerStatus {
	std::string epoch;
	bool halted = false;
	std::string halt_reason;
	//既定で有効にしてよい条件 (spec 第 10 章) を今満たすか。満たさない理由を全部並べる
	bool ready = false;
	std::vector<std::string> readiness_reasons;
};

//人の検収の結論。実行の成否 (state) とは別で、run-check (PR #42) の段ごとの判定を人が見て書く
enum class Acceptance { Passed, Failed };
std::optional<Acceptance> parse_acceptance(std::string_view text);
std::string_view name_of(Acceptance value);

struct SubmitAnswer {
	enum class Kind { Recorded, Duplicate, Conflict, StaleEpoch, Halted } kind = Kind::Recorded;
	Json run;	//Recorded・Duplicate のとき
};
struct LaunchAnswer {
	std::optional<Refusal> refusal;
	std::int64_t claim_by = 0;
};
struct ClaimAnswer {
	bool authorized = false;	//交換用の資格が合ったか
	std::optional<Refusal> refusal;
	std::string key;
	Json work;
	std::int64_t lease_expires_at = 0;
	std::int64_t expires_at = 0;
};
struct ReportAnswer {
	bool authorized = false;	//鍵が合ったか
	std::optional<Refusal> refusal;
	std::int64_t lease_expires_at = 0;
	bool cancel = false;
};
struct FinishAnswer {
	bool authorized = false;
	std::optional<Refusal> refusal;
	bool duplicate = false;
	RunState state = RunState::Unknown;
};

enum class Conclusion { Succeeded, Failed, NotStarted };
std::optional<Conclusion> parse_conclusion(std::string_view text);
std::string_view name_of(Conclusion value);

class Ledger {
public:
	struct Options {
		org::Clock clock;
		std::function<std::string(std::size_t)> random_bytes;	//暗号に使える乱数
		std::string secret;	//32 バイト以上。短ければ std::invalid_argument
		std::filesystem::path epoch_file;
	};
	Ledger(lapilli::sqlite::Database db, Options options);

	LedgerStatus status();

	// ---- 依頼元 ----
	SubmitAnswer submit(const Submission& submission);
	std::optional<Json> find(const std::string& request_id);
	//残してある答えの文 ({state, bytes, cut, text})。文が無ければ空。だれに見せてよいかは、呼ぶ側が確かめる
	std::optional<Json> answer_of(const std::string& request_id);
	//その試行の実行権を、そのワーカーの環境 (か、そのワーカーが取り次ぐ起動先) に渡したか。終わった試行でも true
	bool assigned(const std::string& worker, const WorkflowAttempt& attempt);
	enum class Cancel { Cancelled, Requested, AlreadyOver, NotFound };
	Cancel cancel(const std::string& request_id, const std::string& by);

	// ---- 起動役 (拠点の名乗りは口が確かめる) ----
	std::vector<Json> reserved(const std::string& site_id);
	LaunchAnswer launch(const std::string& site_id, const LaunchAsk& ask);
	std::optional<Refusal> receipt(const std::string& site_id, const Receipt& receipt);

	// ---- ランナー ----
	//その交換用の資格の起動先を任せた拠点。知らない資格なら空
	std::optional<std::string> launcher_site_of(const std::string& credential);
	ClaimAnswer claim(const std::string& credential, const ClaimAsk& ask);
	ReportAnswer report(const std::string& key, const Report& report);
	FinishAnswer finish(const std::string& key, const Finish& finish);
	//起動先がそのワーカーの環境である試行の結果を、鍵の代わりに相手の名前で受ける。数え方は finish と同じ
	FinishAnswer finish_by_worker(const std::string& worker, const Finish& finish);

	// ---- 人 (by は口が確かめた人) ----
	//交換用の資格の値。ここで 1 度だけ返す
	std::string register_target(const TargetForm& form, const std::string& by);
	bool set_target_verified(const std::string& id, bool verified, const std::string& by);
	//text は workflow を読んだ本文。同じ版で中身が違えば false
	bool register_workflow(const std::string& text, const Workflow& workflow, const std::string& by);
	bool set_workflow_enabled(const std::string& id, bool enabled, const std::string& by);
	enum class Resolve { Resolved, NotUnknown, NotFound };
	Resolve resolve(const std::string& request_id, Conclusion conclusion, const std::string& by);
	//終わった要求の検収を人が記録する。まだ動いている・片付けていない unknown には書けない (NotFinished)。
	//書き直しは人の訂正として許し、出来事に残す。state は変えない
	enum class Accept { Recorded, NotFinished, NotFound };
	Accept record_acceptance(const std::string& request_id, Acceptance verdict, const std::string& note, const std::string& by);
	//DB を戻したと人が届ける。世代を上げて止める
	LedgerStatus declare_restored(const std::string& by);
	//戻したことで unknown になった要求が残っていれば false
	bool resume(const std::string& by);
	Json admin_view();

	//期限切れを当てはめ、古い細かい記録を消す
	void sweep();

private:
	//結果を渡しに来た相手。鍵を持つランナーか、接続で確かめたワーカー
	struct Bearer {
		const std::string* key = nullptr;
		const std::string* worker = nullptr;
	};
	FinishAnswer finish_as(const Bearer& bearer, const Finish& finish);

	struct Turn;
	struct Writing;	//書き込み 1 回 (ledger.cpp)
	void synchronize(Turn& turn, const std::optional<LedgerMark>& outside) const;
	void restart(Turn& turn, std::int64_t counter, const std::string& by) const;
	void expire_due(Turn& turn) const;
	void remember(Turn& turn) const;

	std::mutex write_mutex_;
	org::Store store_;
	Options options_;
	EpochFile file_;
};

} // namespace concordia::session_runs
