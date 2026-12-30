// Domain: org-key-budget
// 「考える仕事」の口を、Cc 自身の AI の呼び出し (ai::Caller) で受ける実装。委託に替わるまでの間だけ使う。
//   - 機能 (feature) ごとに 4 本の糸で呼び、応答を待つのはこの中だけ。糸はその機能が初めて頼んだときに作る
//   - 受け取りに来ない答えは 1 時間で捨てる。控えは持たないので、起動し直すと頼み直しになる
// Thread-safety: ask と unavailable は thread-safe。stop は持ち主の 1 本の糸から呼ぶ
#pragma once
#include "ai/caller.hpp"
#include "http/slow_lane.hpp"
#include "thinking/desk.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <utility>

namespace concordia::ai {

class CallerDesk : public thinking::Desk {
public:
	CallerDesk(Caller& caller, std::function<std::int64_t()> now_ms) : caller_(caller), now_ms_(std::move(now_ms)) {}
	~CallerDesk() override { stop(); }
	CallerDesk(const CallerDesk&) = delete;
	CallerDesk& operator=(const CallerDesk&) = delete;

	[[nodiscard]] std::optional<std::string> unavailable() const override { return caller_.unavailable(); }
	std::optional<Reply> ask(const thinking::Work& work) override;
	//呼び出しを止めて、糸が終わるのを待つ。後の ask は stopping の失敗になる
	void stop();

private:
	using Key = std::pair<std::string, std::string>;	//feature・key
	struct Entry {
		std::optional<Reply> reply;	//無ければ考えている途中
		std::int64_t done_at = 0;
	};
	Reply think(const thinking::Work& work);
	void drop_unclaimed();

	Caller& caller_;
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	bool stopping_ = false;
	std::map<Key, Entry> entries_;
	std::map<std::string, std::unique_ptr<http::SlowLane>> lanes_;	//feature ごと
};

} // namespace concordia::ai
