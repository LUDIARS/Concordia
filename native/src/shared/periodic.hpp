// 一定の間隔で 1 つの仕事を回す糸 (TS 版 startSupervisedInterval の代わり)。
// run_at_start なら始めてすぐ 1 回回す (TS 版の setInterval の前の run() と同じ)。
// 仕事が例外を投げても糸は止めず、warn に書いて次の回へ進む。stop() は今の回が終わるのを待つ。
#pragma once
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace concordia::shared {

class Periodic {
public:
	Periodic(std::string name, std::chrono::milliseconds interval, std::function<void()> work, std::function<void(const std::string&)> warn,
		bool run_at_start = false);
	~Periodic();
	Periodic(const Periodic&) = delete;
	Periodic& operator=(const Periodic&) = delete;

	void start();
	void stop();

private:
	void loop();

	std::string name_;
	std::chrono::milliseconds interval_;
	bool run_at_start_ = false;
	std::function<void()> work_;
	std::function<void(const std::string&)> warn_;
	std::mutex mutex_;
	std::condition_variable cv_;
	bool stopping_ = false;
	std::thread thread_;
};

} // namespace concordia::shared
