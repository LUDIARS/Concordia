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

//応答の口。lapilli の Responder は lapilli の server の中だけで作れるため、
//WS /ws を同じポートで受ける http/ws_server と共有できるよう関数で受ける。
//最初の 1 回だけが届き、2 回目以降は false (lapilli の Responder と同じ)
using Responder = std::function<bool(lapilli::http::ServerResponse)>;
using Handler = std::function<void(lapilli::http::ServerRequest&&, Responder)>;

//lapilli の server へ渡す形へ写す (WS を使わない通常起動はこちら)
inline lapilli::http::Handler lapilli_handler(Handler handler) {
	return [handler = std::move(handler)](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) {
		handler(std::move(request),
			[responder](lapilli::http::ServerResponse response) { return responder.send(std::move(response)); });
	};
}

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
Handler lane_handler(std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> handle,
	std::function<bool(const lapilli::http::ServerRequest& request)> slow, SlowLane& lane);

} // namespace concordia::http
