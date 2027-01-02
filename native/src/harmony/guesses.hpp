// Domain: control-cards
// 待つ間に、ありそうな答えの先を計算しておく入れ物。当たれば出来ている物を渡し、外れれば捨てる。
//   - 計算するのは Follow だけ。宣言から作る関数で、外に触る物は入れられない (tools/harmony が断る) ので、捨てても何も残らない
//   - 見ていた物の印 (Version) が変わっていたら、出来ていても渡さない
//   - 持つのは 1 回の待ちの分だけ。次の start、take、stop で前の分は捨てる。計算する糸は 1 本
// Thread-safety: start・take・stop は持ち主の 1 本の糸から呼ぶ
#pragma once
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace concordia::harmony {

template <auto Follow, class Seen, class Answer, class Version, class Result>
class Guesses {
public:
	struct Tally {
		std::size_t made = 0, used = 0;	//計算し終えた数と、そのうち使えた数。差が捨てた計算
	};
	Guesses() : worker_([this] { work(); }) {}
	~Guesses() {
		{
			const std::lock_guard lock(mutex_);
			++round_;
			closing_ = true;
		}
		wake_.notify_one();
		worker_.join();
	}
	Guesses(const Guesses&) = delete;
	Guesses& operator=(const Guesses&) = delete;

	//ありそうな順に計算し始める
	void start(const Version& version, Seen seen, std::vector<Answer> likely) {
		auto shared = std::make_shared<const Seen>(std::move(seen));
		{
			const std::lock_guard lock(mutex_);
			++round_;
			version_ = version;
			seen_ = std::move(shared);
			likely_ = std::move(likely);
			ready_.clear();
		}
		wake_.notify_one();
	}
	//この答えの先が出来ていれば渡す。まだ・外れ・見ていた物が変わった時は無し。どれでも残りは捨てる
	std::optional<Result> take(const Version& version, const Answer& answer) {
		const std::lock_guard lock(mutex_);
		std::optional<Result> out;
		if (version_ && *version_ == version) {
			for (auto& [known, result] : ready_) {
				if (!(known == answer)) continue;
				out = std::move(result);
				++tally_.used;
				break;
			}
		}
		drop();
		return out;
	}
	void stop() {
		const std::lock_guard lock(mutex_);
		drop();
	}
	//頼んだ分が全部出来たか (測定と試験が使う)
	[[nodiscard]] bool settled() const {
		const std::lock_guard lock(mutex_);
		return ready_.size() == likely_.size();
	}
	[[nodiscard]] Tally tally() const {
		const std::lock_guard lock(mutex_);
		return tally_;
	}

private:
	void drop() {
		++round_;
		version_.reset();
		seen_.reset();
		likely_.clear();
		ready_.clear();
	}
	void work() {
		std::unique_lock lock(mutex_);
		while (true) {
			wake_.wait(lock, [this] { return closing_ || ready_.size() < likely_.size(); });
			if (closing_) return;
			const auto round = round_;
			const auto seen = seen_;
			const auto answer = likely_[ready_.size()];
			lock.unlock();
			auto result = Follow(*seen, answer);
			lock.lock();
			++tally_.made;
			if (round == round_) ready_.emplace_back(answer, std::move(result));
		}
	}

	mutable std::mutex mutex_;
	std::condition_variable wake_;
	std::uint64_t round_ = 0;
	std::optional<Version> version_;
	std::shared_ptr<const Seen> seen_;
	std::vector<Answer> likely_;
	std::vector<std::pair<Answer, Result>> ready_;
	Tally tally_;
	bool closing_ = false;
	std::thread worker_;	//ほかの項目が出来てから始める
};

} // namespace concordia::harmony
