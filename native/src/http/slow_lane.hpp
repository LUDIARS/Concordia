// Domain: http-interface
// 外の源を読む口 (今は /v1/gen5/...) を HTTP の I/O の糸から外して答える小さな作業の列。
// 糸の数と待ち行列の長さに上限を持ち、溢れたら 503 busy をすぐ返す (I/O の糸を止めない)。
#pragma once
#include <lapilli/http/server.hpp>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace concordia::http {

class SlowLane {
public:
	using Job = std::function<void()>;
	SlowLane(unsigned threads, std::size_t queue_limit);
	~SlowLane();
	SlowLane(const SlowLane&) = delete;
	SlowLane& operator=(const SlowLane&) = delete;

	//積めれば true。溢れた・止めた後は false
	bool post(Job job);
	//待っている仕事は捨てずに終わらせてから糸を止める
	void stop();

private:
	void run();
	std::mutex mutex_;
	std::condition_variable wake_;
	std::deque<Job> queue_;
	std::size_t limit_;
	bool stopping_ = false;
	std::vector<std::thread> threads_;
};

//slow(request) に当たる要求は lane で、それ以外は I/O の糸でそのまま答える
lapilli::http::Handler lane_handler(std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> handle,
	std::function<bool(const lapilli::http::ServerRequest& request)> slow, SlowLane& lane);

} // namespace concordia::http
