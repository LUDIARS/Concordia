// Domain: service-chain
#include "chain/work_threads.hpp"

#include <utility>

namespace concordia::chain {

WorkThreads::Started WorkThreads::start(std::function<void()> work) {
	reap();
	const std::lock_guard lock(mutex_);
	if (stopping_) return Started::stopping;
	if (threads_.size() >= limit_) return Started::full;
	const auto number = next_++;
	threads_.emplace(number, std::jthread([this, number, work = std::move(work)] {
		work();
		const std::lock_guard done(mutex_);
		finished_.push_back(number);
	}));
	return Started::yes;
}

void WorkThreads::reap() {
	std::vector<std::jthread> done;	//錠の外で終わりを待つ
	const std::lock_guard lock(mutex_);
	for (const auto number : std::exchange(finished_, {})) {
		const auto found = threads_.find(number);
		if (found == threads_.end()) continue;
		done.push_back(std::move(found->second));
		threads_.erase(found);
	}
}

void WorkThreads::stop() {
	std::map<std::uint64_t, std::jthread> threads;
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
		threads.swap(threads_);
	}
	threads.clear();	//終わりを待つ
}

} // namespace concordia::chain
