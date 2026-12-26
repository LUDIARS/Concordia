// Domain: persistence
#include "shared/periodic.hpp"

#include <exception>

namespace concordia::shared {

Periodic::Periodic(std::string name, std::chrono::milliseconds interval, std::function<void()> work, std::function<void(const std::string&)> warn,
	bool run_at_start)
	: name_(std::move(name)), interval_(interval), run_at_start_(run_at_start), work_(std::move(work)), warn_(std::move(warn)) {}

Periodic::Periodic(std::string name, std::chrono::milliseconds interval, std::chrono::milliseconds first_after, std::function<void()> work,
	std::function<void(const std::string&)> warn)
	: name_(std::move(name)), interval_(interval), first_after_(first_after), work_(std::move(work)), warn_(std::move(warn)) {}

Periodic::~Periodic() { stop(); }

void Periodic::start() {
	const std::lock_guard lock(mutex_);
	if (thread_.joinable()) return;
	stopping_ = false;
	thread_ = std::thread([this] { loop(); });
}

void Periodic::stop() {
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	cv_.notify_all();
	if (thread_.joinable()) thread_.join();
}

void Periodic::trigger() {
	{
		const std::lock_guard lock(mutex_);
		triggered_ = true;
	}
	cv_.notify_all();
}

void Periodic::loop() {
	std::unique_lock lock(mutex_);
	bool first = run_at_start_;
	bool waited_first = !first_after_.has_value();
	while (!stopping_) {
		if (!first) {
			const auto wait = waited_first ? interval_ : *first_after_;
			waited_first = true;
			if (cv_.wait_for(lock, wait, [this] { return stopping_ || triggered_; }) && stopping_) break;
		}
		first = false;
		triggered_ = false;
		lock.unlock();
		try {
			work_();
		} catch (const std::exception& error) {
			warn_(name_ + " failed: " + error.what());
		} catch (...) {
			warn_(name_ + " failed");
		}
		lock.lock();
	}
}

} // namespace concordia::shared
