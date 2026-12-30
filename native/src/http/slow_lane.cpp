// Domain: http-interface
#include "http/slow_lane.hpp"

#include <lapilli/json.hpp>

#include <memory>

namespace concordia::http {

SlowLane::SlowLane(unsigned threads, std::size_t queue_limit) : limit_(queue_limit) {
	for (unsigned i = 0; i < threads; ++i) threads_.emplace_back([this] { run(); });
}

SlowLane::~SlowLane() {
	stop();
}

bool SlowLane::post(Job job) {
	{
		std::lock_guard lock(mutex_);
		if (stopping_ || queue_.size() >= limit_) return false;
		queue_.push_back(std::move(job));
	}
	wake_.notify_one();
	return true;
}

void SlowLane::stop() {
	{
		std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	wake_.notify_all();
	for (auto& thread : threads_) {
		if (thread.joinable()) thread.join();
	}
	threads_.clear();
}

void SlowLane::run() {
	for (;;) {
		Job job;
		{
			std::unique_lock lock(mutex_);
			wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
			if (queue_.empty()) return;
			job = std::move(queue_.front());
			queue_.pop_front();
		}
		try {
			job();
		} catch (...) {
			//仕事の中で答える。ここに来た例外は捨てる (Responder を捨てれば server が 500 にする)
		}
	}
}

lapilli::http::Handler lane_handler(std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> handle,
	std::function<bool(const lapilli::http::ServerRequest& request)> slow, SlowLane& lane) {
	auto inline_answer = [handle](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) { responder.send(handle(request)); };
	return divert(std::move(handle), std::move(slow), lane, std::move(inline_answer));
}

lapilli::http::Handler divert(std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> handle,
	std::function<bool(const lapilli::http::ServerRequest& request)> matches, SlowLane& lane, lapilli::http::Handler rest) {
	return [handle = std::move(handle), matches = std::move(matches), &lane, rest = std::move(rest)](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) {
		if (!matches(request)) {
			rest(std::move(request), std::move(responder));
			return;
		}
		auto shared = std::make_shared<lapilli::http::ServerRequest>(std::move(request));
		const bool queued = lane.post([handle, shared, responder] { responder.send(handle(*shared)); });
		if (!queued) {
			lapilli::Json body = lapilli::Json::object();
			body["error"] = "busy";
			auto response = lapilli::http::ServerResponse::json(503, lapilli::json::stringify(body));
			lapilli::http::set_header(response.headers, "retry-after", "1");
			responder.send(std::move(response));
		}
	};
}

} // namespace concordia::http
