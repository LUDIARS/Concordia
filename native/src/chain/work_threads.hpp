// Domain: service-chain
// 頼んだ仕事を終わりまで追う糸。仕事ごとに 1 本。終わった糸は、次に始めるときに片付ける。
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace concordia::chain {

//Thread-safety: thread-safe。仕事の中から start を呼んでよい。stop は呼ばない
class WorkThreads {
public:
	explicit WorkThreads(std::size_t limit) : limit_(limit) {}
	~WorkThreads() { stop(); }
	WorkThreads(const WorkThreads&) = delete;
	WorkThreads& operator=(const WorkThreads&) = delete;

	enum class Started : std::uint8_t { yes, full, stopping };
	//work は例外を投げない
	Started start(std::function<void()> work);
	//これより後は始めない。動いている仕事の終わりを待つ。重ねて呼んでよい
	void stop();

private:
	void reap();

	const std::size_t limit_;
	std::mutex mutex_;
	bool stopping_ = false;
	std::uint64_t next_ = 1;
	std::map<std::uint64_t, std::jthread> threads_;
	std::vector<std::uint64_t> finished_;
};

} // namespace concordia::chain
