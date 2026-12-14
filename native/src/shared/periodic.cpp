#include "shared/periodic.hpp"

#include <exception>

namespace concordia::shared {

Periodic::Periodic(std::string name, std::chrono::milliseconds interval, std::function<void()> work, std::function<void(const std::string&)> warn)
	: name_(std::move(name)), interval_(interval), work_(std::move(work)), warn_(std::move(warn)) {}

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

void Periodic::loop() {
	std::unique_lock lock(mutex_);
	while (!stopping_) {
		if (cv_.wait_for(lock, interval_, [this] { return stopping_; })) break;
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
