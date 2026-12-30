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

//Thread-safety: thread-safe (post はどの糸からでも呼べる)。例外は stop で、持ち主の 1 本の糸から呼ぶ。再入: 仕事の中から post は呼べるが、stop は呼ばない (自分の糸を待つ)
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

//lane に当たる要求だけを lane で答え、それ以外は rest に渡す
lapilli::http::Handler divert(std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> handle,
	std::function<bool(const lapilli::http::ServerRequest& request)> matches, SlowLane& lane, lapilli::http::Handler rest);

} // namespace concordia::http
