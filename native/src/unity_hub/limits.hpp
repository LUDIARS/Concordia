// 数え上げと間引き (TS 版 domain/rate-limit.ts、計画の決定 67)。状態はメモリだけで、起動し直せば数え直しになる。
// 時刻は呼ぶ側が渡す。
// Thread-safety: thread-safe
#pragma once
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

inline constexpr std::size_t kConnectionsPerToken = 2;
inline constexpr std::size_t kRequestsPerMinute = 60;	//1 接続 (HTTP は 1 トークン)
inline constexpr std::size_t kPostsPerMinute = 10;	//1 人
inline constexpr std::int64_t kHourMs = 60 * 60 * 1000;
inline constexpr std::chrono::milliseconds kAuthTimeout{5000};

//鍵ごとに直近 1 分の件数を数える (滑る窓)
class MinuteLimiter {
public:
	explicit MinuteLimiter(std::size_t limit) : limit_(limit) {}

	//数えてよければ数えて true
	bool try_hit(const std::string& key, std::int64_t now_ms) {
		const std::lock_guard lock(mutex_);
		auto& recent = hits_[key];
		std::erase_if(recent, [&](std::int64_t at) { return at <= now_ms - kWindowMs; });
		if (recent.size() >= limit_) return false;
		recent.push_back(now_ms);
		return true;
	}

private:
	static constexpr std::int64_t kWindowMs = 60 * 1000;
	std::size_t limit_;
	std::mutex mutex_;
	std::map<std::string, std::vector<std::int64_t>> hits_;
};

//鍵ごとに窓の間 1 回だけ通す
class Throttle {
public:
	explicit Throttle(std::int64_t window_ms) : window_ms_(window_ms) {}

	bool try_pass(const std::string& key, std::int64_t now_ms) {
		const std::lock_guard lock(mutex_);
		const auto it = last_.find(key);
		if (it != last_.end() && now_ms - it->second < window_ms_) return false;
		last_[key] = now_ms;
		return true;
	}

private:
	std::int64_t window_ms_;
	std::mutex mutex_;
	std::map<std::string, std::int64_t> last_;
};

} // namespace concordia::unity_hub
