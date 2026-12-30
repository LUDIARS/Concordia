// Domain: gen5-flow
// 送り手の永続ジョブの走らせ手 (TS 版 application/job-runner.ts と job-outcome.ts の写し、CC-GEN5-DRIVE-03)。
// 列は 2 本: 振り分け・採用・実装 (短い、1 回 5 件) と再試遊 (長い、同時 1 本)。列ごとに糸を 1 本持つ。
// 走らせる手 (handler) が無い種類のジョブは取り出さず pending のまま残す (C++ 版は P4 で配分の手を足す)。
#pragma once
#include "gen5/driver_ports.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace concordia::gen5 {

struct JobOutcome {
	enum class Kind { Done, Failed, Retry };
	Kind kind = Kind::Done;
	std::string reason;
	std::int64_t delay_ms = 0;
	bool count_attempt = false;
	PayloadPatch payload;

	static JobOutcome done(PayloadPatch payload = {});
	static JobOutcome failed(std::string reason, PayloadPatch payload = {});
	static JobOutcome retry(std::string reason, std::int64_t delay_ms, bool count_attempt, PayloadPatch payload = {});
};

//相手に届かないときの次の試行までの間 (1 分から倍々、上限 1 時間)
std::int64_t transport_retry_delay(int attempts);

using JobHandler = std::function<JobOutcome(const Job&, const EnabledProject&, const std::atomic<bool>& cancelled)>;
using WarnFn = std::function<void(const std::string& message)>;
using NowFn = std::function<std::int64_t()>;

struct JobRunnerDeps {
	JobStore* store = nullptr;
	const ProjectDirectory* projects = nullptr;
	std::map<JobKind, JobHandler> handlers;
	NowFn now;
	WarnFn warn;
	std::chrono::milliseconds interval{5000};
};

//Thread-safety: thread-safe (tick はどの糸からでも呼べる)。例外は start・stop・drain_all_once で、持ち主の 1 本の糸から呼ぶ。再入: ジョブの中から tick は呼べるが、stop は呼ばない (自分の糸を待つ)
class JobRunner {
public:
	explicit JobRunner(JobRunnerDeps deps);
	~JobRunner();
	JobRunner(const JobRunner&) = delete;
	JobRunner& operator=(const JobRunner&) = delete;

	//前のプロセスが running のまま残したジョブを戻し、列の糸を起こす
	void start();
	//列を起こす (ジョブを積んだとき)。待たずに返る
	void tick();
	//止めて、走っている処理の終わりを待つ
	void stop();

	//テスト用: 列を 1 回だけ回す (糸を使わない)
	void drain_all_once();
	void run_one(const Job& job);
	//走らせる手のある種類 (列ごと)
	std::vector<std::vector<JobKind>> lane_kinds() const;

private:
	struct Lane {
		std::vector<JobKind> kinds;
		int batch = 1;
		bool wake = false;
		std::thread thread;
	};
	void lane_loop(Lane& lane);
	void drain(const Lane& lane);

	JobRunnerDeps deps_;
	std::vector<std::unique_ptr<Lane>> lanes_;
	std::mutex mutex_;
	std::condition_variable cv_;
	std::atomic<bool> stopped_{false};
	bool started_ = false;
};

} // namespace concordia::gen5
