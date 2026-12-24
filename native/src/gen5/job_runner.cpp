// Domain: gen5-flow
#include "gen5/job_runner.hpp"

#include <algorithm>
#include <exception>

namespace concordia::gen5 {

JobOutcome JobOutcome::done(PayloadPatch payload) {
	JobOutcome o;
	o.kind = Kind::Done;
	o.payload = std::move(payload);
	return o;
}

JobOutcome JobOutcome::failed(std::string reason, PayloadPatch payload) {
	JobOutcome o;
	o.kind = Kind::Failed;
	o.reason = std::move(reason);
	o.payload = std::move(payload);
	return o;
}

JobOutcome JobOutcome::retry(std::string reason, std::int64_t delay_ms, bool count_attempt, PayloadPatch payload) {
	JobOutcome o;
	o.kind = Kind::Retry;
	o.reason = std::move(reason);
	o.delay_ms = delay_ms;
	o.count_attempt = count_attempt;
	o.payload = std::move(payload);
	return o;
}

std::int64_t transport_retry_delay(int attempts) {
	constexpr std::int64_t base = 60'000;
	constexpr std::int64_t max = 60 * 60'000;
	const int exponent = std::min(std::max(attempts - 1, 0), 6);
	return std::min(base * (std::int64_t{1} << exponent), max);
}

JobRunner::JobRunner(JobRunnerDeps deps) : deps_(std::move(deps)) {
	const std::vector<std::pair<std::vector<JobKind>, int>> layout = {
		{{JobKind::Proposal, JobKind::Adoption, JobKind::Implement}, 5},
		{{JobKind::Replay}, 1},
	};
	for (const auto& [kinds, batch] : layout) {
		auto lane = std::make_unique<Lane>();
		for (auto kind : kinds) {
			if (deps_.handlers.count(kind)) lane->kinds.push_back(kind);
		}
		lane->batch = batch;
		if (!lane->kinds.empty()) lanes_.push_back(std::move(lane));
	}
}

JobRunner::~JobRunner() { stop(); }

std::vector<std::vector<JobKind>> JobRunner::lane_kinds() const {
	std::vector<std::vector<JobKind>> out;
	for (const auto& lane : lanes_) out.push_back(lane->kinds);
	return out;
}

void JobRunner::start() {
	const int recovered = deps_.store->recover_running(deps_.now());
	if (recovered > 0) deps_.warn("gen5 jobs left running by the previous process were requeued (" + std::to_string(recovered) + ")");
	std::lock_guard lock(mutex_);
	if (started_ || stopped_) return;
	started_ = true;
	for (auto& lane : lanes_) {
		lane->wake = true;
		lane->thread = std::thread([this, raw = lane.get()] { lane_loop(*raw); });
	}
}

void JobRunner::tick() {
	{
		std::lock_guard lock(mutex_);
		for (auto& lane : lanes_) lane->wake = true;
	}
	cv_.notify_all();
}

void JobRunner::stop() {
	{
		std::lock_guard lock(mutex_);
		if (stopped_.exchange(true)) return;
	}
	cv_.notify_all();
	for (auto& lane : lanes_) {
		if (lane->thread.joinable()) lane->thread.join();
	}
}

void JobRunner::lane_loop(Lane& lane) {
	while (true) {
		{
			std::unique_lock lock(mutex_);
			cv_.wait_for(lock, deps_.interval, [&] { return stopped_.load() || lane.wake; });
			if (stopped_) return;
			lane.wake = false;
		}
		try {
			drain(lane);
		} catch (const std::exception& e) {
			deps_.warn(std::string("gen5 job lane failed: ") + e.what());
		}
	}
}

void JobRunner::drain_all_once() {
	for (const auto& lane : lanes_) drain(*lane);
}

void JobRunner::drain(const Lane& lane) {
	const auto jobs = deps_.store->due(lane.kinds, deps_.now(), lane.batch);
	for (const auto& job : jobs) {
		if (stopped_) return;
		run_one(job);
	}
}

void JobRunner::run_one(const Job& job) {
	JobStore& store = *deps_.store;
	if (!store.claim(job.key, deps_.now())) return;
	const auto project = deps_.projects->by_code(job.project_code);
	if (!project) {
		//設定から外した: 回さずに終える (再び有効にしても古いジョブは走らせない)
		store.finish(job.key, JobState::Failed, deps_.now(), {}, std::string("Gen5 が無効なプロジェクトです"));
		return;
	}
	JobOutcome outcome;
	const auto handler = deps_.handlers.find(job.kind);
	if (handler == deps_.handlers.end()) {
		//取り出した後に手が外れることは無いが、念のため戻す
		outcome = JobOutcome::retry("no_handler", 5 * 60'000, false);
	} else {
		try {
			outcome = handler->second(job, *project, stopped_);
		} catch (const std::exception& e) {
			//予期しない失敗: 回数を数えて後でやり直す (理由は内部の短い文だけ)
			outcome = JobOutcome::retry("unexpected_error", 5 * 60'000, true);
			deps_.warn("gen5 job threw (" + job.key + "): " + e.what());
		}
	}
	const std::int64_t at = deps_.now();
	switch (outcome.kind) {
	case JobOutcome::Kind::Retry:
		store.retry(job.key, at + outcome.delay_ms, at, job.attempts + (outcome.count_attempt ? 1 : 0), outcome.payload, outcome.reason);
		return;
	case JobOutcome::Kind::Failed:
		store.finish(job.key, JobState::Failed, at, outcome.payload, outcome.reason);
		return;
	case JobOutcome::Kind::Done:
		store.finish(job.key, JobState::Done, at, outcome.payload, std::nullopt);
		return;
	}
}

} // namespace concordia::gen5
