// Domain: persistence
// 一定の間隔で 1 つの仕事を回す糸 (TS 版 startSupervisedInterval の代わり)。
// run_at_start なら始めてすぐ 1 回回す (TS 版の setInterval の前の run() と同じ)。
// first_after を渡すと最初の回だけその時間で回す (TS 版の setTimeout で遅らせた初回と同じ)。
// trigger() は待ちを切り上げて次の回をすぐ回す (回っている最中なら、その回の後にもう 1 回)。
// 仕事が例外を投げても糸は止めず、warn に書いて次の回へ進む。stop() は今の回が終わるのを待つ。
#pragma once
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace concordia::shared {

//Thread-safety: thread-safe (trigger はどの糸からでも呼べる)。例外は start と stop で、持ち主の 1 本の糸から呼ぶ。再入: work は鍵を外して呼ぶので trigger は呼べるが、stop は呼ばない (自分の糸を待つ)
class Periodic {
public:
	Periodic(std::string name, std::chrono::milliseconds interval, std::function<void()> work, std::function<void(const std::string&)> warn,
		bool run_at_start = false);
	Periodic(std::string name, std::chrono::milliseconds interval, std::chrono::milliseconds first_after, std::function<void()> work,
		std::function<void(const std::string&)> warn);
	~Periodic();
	Periodic(const Periodic&) = delete;
	Periodic& operator=(const Periodic&) = delete;

	void start();
	void stop();
	void trigger();

private:
	void loop();

	std::string name_;
	std::chrono::milliseconds interval_;
	bool run_at_start_ = false;
	std::optional<std::chrono::milliseconds> first_after_;
	bool triggered_ = false;
	std::function<void()> work_;
	std::function<void(const std::string&)> warn_;
	std::mutex mutex_;
	std::condition_variable cv_;
	bool stopping_ = false;
	std::thread thread_;
};

} // namespace concordia::shared
