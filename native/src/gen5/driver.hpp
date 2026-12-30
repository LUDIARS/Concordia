// Domain: gen5-flow
// Gen5 の送り手の入口 (TS 版 application/driver.ts の写し、spec/feature/gen5-flow-driver.md 契約 C2)。
//
// 変更列に入った記録・受付台帳の記録・Revisor への提出と終局通知を受け、Gen5 が有効なプロジェクトなら:
// - 段階の切り替わりと周回を積む
// - di:improvement_proposal → cc:gen5-proposal を積み、振り分けジョブを作る
// - cf:adoption → Actio のタスクを作るジョブ
// - cc:gen5-actio-task → 実装のジョブ
// - 受付台帳の queued → 再試遊のジョブ (replay の設定があれば)
// - Revisor への提出 → cc:gen5-review-started、終局通知 → cc:gen5-review-verdict
// ジョブを走らせる手は C++ 版では P4 の配分で足す (計画の決定 13・18)。ここは記録とジョブを積むまで。
//
// 観測は 1 本の糸で順に処理する。失敗は warn に残し、呼び手へ投げない。
#pragma once
#include "gen5/driver_ports.hpp"
#include "gen5/stage_tracker.hpp"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace concordia::gen5 {

struct MergeReturnRecord {
	std::string observation_key;
	std::string project_code;
	std::string merge_commit_sha;
	std::string branch;
	std::string status;
};

struct SubmittedReview {
	std::string id;
	long long number = 0;
	std::string repository;
	std::string head_ref;
	std::optional<std::string> head_sha;
};

struct DriverDeps {
	const ProjectDirectory* projects = nullptr;
	StageTracker* tracker = nullptr;
	EventWriter* writer = nullptr;
	JobStore* jobs = nullptr;
	std::function<std::int64_t()> now;
	std::function<void()> wake;	//ジョブを積んだら走らせ手を起こす (待たずに返る)
	std::function<void(const std::string&)> warn;
};

//改善提案の受け付けの記録の summary (TS 版 proposal-job.ts gen5ProposalSummary、1900 字で詰める)
std::string proposal_summary(std::string_view origin_summary);

//Thread-safety: thread-safe (on_* と idle はどの糸からでも呼べる)。例外は stop で、持ち主の 1 本の糸から呼ぶ。再入: 観測の処理の中から on_* は積めるが、idle と stop は呼ばない (自分を待つ)
class Driver {
public:
	explicit Driver(DriverDeps deps);
	~Driver();
	Driver(const Driver&) = delete;
	Driver& operator=(const Driver&) = delete;

	void on_event(ObservedEvent event);
	void on_merge_return(MergeReturnRecord record);
	void on_review_submitted(SubmittedReview review);
	//Revisor の終局通知 (出所と本文)。終局の書式でなければ何もしない
	void on_revisor_notice(std::optional<std::string> source, std::string text, std::int64_t ts);

	//積んだ観測が処理し終わるのを待つ (テストと停止のため)
	void idle();
	void stop();

private:
	void enqueue(const char* label, std::function<void()> work);
	void loop();
	void handle_event(const ObservedEvent& event);
	void handle_merge_return(const MergeReturnRecord& record);
	void handle_review_submitted(const SubmittedReview& review);
	void add_job(JobKind kind, const std::string& project_code, const std::string& origin_key, std::optional<std::string> payload = std::nullopt);

	DriverDeps deps_;
	std::mutex mutex_;
	std::condition_variable cv_;
	std::condition_variable idle_cv_;
	std::deque<std::pair<const char*, std::function<void()>>> queue_;
	bool busy_ = false;
	bool stopped_ = false;
	std::thread thread_;
};

} // namespace concordia::gen5
