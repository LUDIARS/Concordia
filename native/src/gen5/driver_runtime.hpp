// Domain: gen5-flow
// Gen5 の送り手の組み立て (TS 版 driver-runtime.ts の写しのうち C++ 版に作る分)。
// CONCORDIA_GEN5_PROJECTS が空なら作らない (他のプロジェクトに影響しない)。
// 変更列は seq で見張る (起動したときの最後の seq より後を、間隔ごとに読む)。TS 版の購読と同じく、起動前の記録は拾わない。
// 記録とジョブを積む。配分の口 (tasks) があれば実装のジョブを台帳へ出す (計画の決定 21)。
// Actio の口 (actio) があれば採用のジョブで Actio にタスクを作る (計画の決定 38)。
// 提案・再試遊のジョブの手はまだ無く (LLM・試遊の起動)、それらは pending のまま残る。
#pragma once
#include "gen5/adoption_job.hpp"
#include "gen5/driver.hpp"
#include "gen5/driver_adapters.hpp"
#include "gen5/implement_job.hpp"
#include "gen5/job_runner.hpp"
#include "gen5/job_store.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace concordia::gen5 {

struct DriverRuntimeOptions {
	std::string db_path;
	lapilli::sqlite::OpenOptions open;
	ProjectsConfig config;
	std::map<JobKind, JobHandler> handlers;	//テストや後の段で足す手
	TaskDistributor* tasks = nullptr;	//あれば実装のジョブを配分に出す (連合の口があるときだけ)
	ActioTaskWriter* actio = nullptr;	//あれば採用のジョブで Actio にタスクを作る
	std::function<std::int64_t()> now;
	std::function<void(const std::string&)> warn;
	std::chrono::milliseconds poll_interval{2000};
	std::chrono::milliseconds job_interval{5000};
};

//Thread-safety: thread-compatible (create・start・stop・poll_once は持ち主の 1 本の糸から。start の後の poll_once は feed_ の糸だけが呼ぶ)。再入: 呼び返しから stop を呼ばない (自分の糸を待つ)
class DriverRuntime {
public:
	//config が空なら nullptr
	static std::unique_ptr<DriverRuntime> create(DriverRuntimeOptions options);
	~DriverRuntime();

	void start();
	void stop();
	//変更列をいま 1 回読む (テスト用。見張りの糸と同じ処理)
	void poll_once();

	Driver& driver() { return *driver_; }
	JobRunner& runner() { return *runner_; }
	SqliteJobStore& jobs() { return *jobs_; }
	management::EventLog& events() { return *events_; }
	const ProjectDirectory& projects() const { return *projects_; }

private:
	explicit DriverRuntime(DriverRuntimeOptions options);
	void feed_loop();

	DriverRuntimeOptions options_;
	std::mutex projects_mutex_;
	lapilli::sqlite::Database projects_db_;
	std::unique_ptr<management::EventLog> events_;
	std::unique_ptr<SqliteJobStore> jobs_;
	std::unique_ptr<RegisteredGen5Projects> projects_;
	std::unique_ptr<EventLogLedger> ledger_;
	std::unique_ptr<EventLogWriter> writer_;
	std::unique_ptr<StageTracker> tracker_;
	std::unique_ptr<ImplementJob> implement_;
	std::unique_ptr<AdoptionJob> adoption_;
	std::unique_ptr<JobRunner> runner_;
	std::unique_ptr<Driver> driver_;
	std::int64_t cursor_ = 0;
	std::mutex feed_mutex_;
	std::condition_variable feed_cv_;
	bool stopping_ = false;
	bool started_ = false;
	std::thread feed_;
};

} // namespace concordia::gen5
