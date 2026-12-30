// Domain: execution-worker
// 同じ PC の Nexus が申告した、使えるモデルの一覧 (spec/feature/execution-worker.md 第 6 章)。正本は Nexus で、ここは期限までの写しだけ。
// 控えには書かない。ワーカーが上がり直したら、Nexus が次に申告するまで空になる。
// Thread-safety: thread-safe
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::worker {

class Capabilities {
public:
	explicit Capabilities(std::function<std::int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}

	//申告 1 つで全部を入れ替える。形が違えば理由 (英語の 1 行) で、前の物のまま
	std::string declare(const std::string& body);
	//期限の内の物。状態の 1 件の形 (state_mirror/envelope.hpp)
	std::vector<lapilli::Json> items();
	//いつまで有効か。無ければ nullopt
	std::optional<std::int64_t> until();

private:
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::vector<lapilli::Json> items_;
	std::int64_t observed_at_ = 0;	//最後に受けた申告の時刻。期限が切れても忘れない
	std::int64_t expires_at_ = 0;
};

} // namespace concordia::worker
