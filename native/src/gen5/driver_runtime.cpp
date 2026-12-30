// Domain: gen5-flow
#include "gen5/driver_runtime.hpp"

#include <exception>
#include <utility>

namespace concordia::gen5 {

namespace {
constexpr int kPollBatch = 100;
}

std::unique_ptr<DriverRuntime> DriverRuntime::create(DriverRuntimeOptions options) {
	if (options.config.empty()) return nullptr;
	return std::unique_ptr<DriverRuntime>(new DriverRuntime(std::move(options)));
}

DriverRuntime::DriverRuntime(DriverRuntimeOptions options)
	: options_(std::move(options)), projects_db_(lapilli::sqlite::Database::open(options_.db_path, options_.open)) {
	using lapilli::sqlite::Database;
	events_ = std::make_unique<management::EventLog>(Database::open(options_.db_path, options_.open));
	jobs_ = std::make_unique<SqliteJobStore>(Database::open(options_.db_path, options_.open));
	projects_ = std::make_unique<RegisteredGen5Projects>([this] {
		std::lock_guard lock(projects_mutex_);
		return read_registered_projects(projects_db_);
	}, options_.config);
	ledger_ = std::make_unique<EventLogLedger>(*events_);
	writer_ = std::make_unique<EventLogWriter>(*events_, options_.now);
	tracker_ = std::make_unique<StageTracker>(*ledger_, *writer_);
	auto handlers = options_.handlers;
	if (options_.tasks && !handlers.contains(JobKind::Implement)) {
		implement_ = std::make_unique<ImplementJob>(ImplementJobDeps{ledger_.get(), writer_.get(), options_.tasks, options_.now});
		handlers[JobKind::Implement] = [this](const Job& job, const EnabledProject& project, const std::atomic<bool>&) {
			return implement_->run(job, project);
		};
	}
	if (options_.actio && !handlers.contains(JobKind::Adoption)) {
		adoption_ = std::make_unique<AdoptionJob>(AdoptionJobDeps{ledger_.get(), writer_.get(), options_.actio});
		handlers[JobKind::Adoption] = [this](const Job& job, const EnabledProject& project, const std::atomic<bool>&) {
			return adoption_->run(job, project);
		};
	}
	runner_ = std::make_unique<JobRunner>(JobRunnerDeps{jobs_.get(), projects_.get(), std::move(handlers), options_.now, options_.warn,
		options_.job_interval});
	driver_ = std::make_unique<Driver>(DriverDeps{projects_.get(), tracker_.get(), writer_.get(), jobs_.get(), options_.now,
		[this] { runner_->tick(); }, options_.warn});
	cursor_ = events_->max_seq();
}

DriverRuntime::~DriverRuntime() { stop(); }

void DriverRuntime::start() {
	{
		std::lock_guard lock(feed_mutex_);
		if (started_ || stopping_) return;
		started_ = true;
	}
	runner_->start();
	feed_ = std::thread([this] { feed_loop(); });
}

void DriverRuntime::stop() {
	{
		std::lock_guard lock(feed_mutex_);
		if (stopping_) return;
		stopping_ = true;
	}
	feed_cv_.notify_all();
	if (feed_.joinable()) feed_.join();
	runner_->stop();
	driver_->idle();
	driver_->stop();
}

void DriverRuntime::poll_once() {
	while (true) {
		const auto batch = events_->after(cursor_, kPollBatch);
		for (const auto& event : batch) {
			driver_->on_event(to_observed_event(event));
			cursor_ = event.seq;
		}
		if (std::cmp_less(batch.size(), kPollBatch)) return;
	}
}

void DriverRuntime::feed_loop() {
	while (true) {
		{
			std::unique_lock lock(feed_mutex_);
			feed_cv_.wait_for(lock, options_.poll_interval, [this] { return stopping_; });
			if (stopping_) return;
		}
		try {
			poll_once();
		} catch (const std::exception& e) {
			options_.warn(std::string("gen5 event feed failed: ") + e.what());
		}
	}
}

} // namespace concordia::gen5
