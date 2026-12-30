// Domain: team-discussion-conversation
#include "discussion/facilitator.hpp"

#include "shared/narrow.hpp"

#include <algorithm>

namespace concordia::discussion {

namespace {

constexpr std::int64_t kRetryMs = 30'000;

} // namespace

void Facilitator::tick() {
	if (stopping_) return;
	if (!recovered_) {
		recovered_ = true;
		try {
			store_.recover();
		} catch (const std::exception&) {
			ports_.warn("team discussion facilitation recovery could not be saved");
		}
	}
	try {
		process_next();
	} catch (const std::exception&) {
		ports_.warn("team discussion facilitation work could not be saved");
	}
}

void Facilitator::process_next() {
	if (waiting_) {
		receive_evaluation();
		if (!waiting_) return;
	}
	const auto now = ports_.now();
	const auto jobs = store_.candidates();
	const auto job = std::find_if(jobs.begin(), jobs.end(), [&](const Candidate& candidate) {
		if (!ports_.owns_team(candidate.team_id) || !ports_.history_ready(candidate.team_id)) return false;
		if (!candidate.ready) return !waiting_ && is_quiet(candidate.last_post_at, now);
		const auto retry = retry_after_.find(candidate.channel_id);
		return retry == retry_after_.end() || retry->second <= now;
	});
	if (job == jobs.end()) return;
	retry_after_.erase(job->channel_id);
	if (job->ready) deliver(*job);
	else evaluate(*job);
}

void Facilitator::evaluate(const Candidate& job) {
	if (!store_.claim(job)) return;
	Evaluation evaluation{job, "summary:" + job.team_id + ":" + job.channel_id + ":" + job.latest_id, {}, {}};
	try {
		auto evidence = prepare_evidence(job, store_.posts(job), ports_.evidence, [&] { return !stopping_ && ports_.owns_team(job.team_id); });
		evaluation.prompt = evaluation_prompt(job.current_summary, evidence.posts);
		evaluation.images = std::move(evidence.images);
	} catch (const std::exception&) {
		//確保した範囲は失敗として残す
		store_.save_decision(job, std::nullopt);
		ports_.warn("team discussion evaluation failed for channel " + job.channel_id);
		return;
	}
	waiting_ = std::move(evaluation);
	receive_evaluation();
}

void Facilitator::receive_evaluation() {
	std::optional<RunResult> result;
	try {
		result = ports_.run(waiting_->key, waiting_->prompt, waiting_->images);
		if (!result) return;
	} catch (const std::exception&) {
		result.emplace();
	}
	const auto job = std::move(waiting_->job);
	waiting_.reset();
	const auto decision = parse_decision(result->text, result->ok && !stopping_ && ports_.owns_team(job.team_id));
	store_.save_decision(job, decision);
	if (!decision) ports_.warn("team discussion evaluation failed for channel " + job.channel_id);
}

void Facilitator::deliver(const Candidate& job) {
	if (!job.delta || !job.proposed_summary) throw std::runtime_error("Ready discussion is missing its decision");
	const int part = shared::narrow<int>(job.receipt_ids.size());
	if (!store_.claim_delivery(job)) return;
	std::optional<Receipt> receipt;
	try {
		Delivery delivery;
		static_cast<Scope&>(delivery) = job;
		delivery.through = job.latest_id;
		delivery.delta = *job.delta;
		delivery.part = part;
		if (part == 0 || store_.has_daily_range(job)) delivery.day = job.day.date;
		receipt = ports_.deliver(delivery);
	} catch (const DeliveryRetryable&) {
		store_.save_delivery(job, std::nullopt, false, "ready");
		retry_after_[job.channel_id] = ports_.now() + kRetryMs;
		ports_.warn("team discussion daily delivery will retry for channel " + job.channel_id);
		return;
	} catch (const std::exception& error) {
		const bool rejected = dynamic_cast<const DeliveryRejected*>(&error) != nullptr && part == 0 && !store_.has_daily_range(job);
		const char* state = rejected ? "failed" : "unknown";
		store_.save_delivery(job, std::nullopt, false, state);
		ports_.warn(std::string("team discussion delivery ") + state + " for channel " + job.channel_id);
		return;
	}
	const bool done = reaches_checkpoint(receipt);
	store_.save_delivery(job, receipt, done, done ? "done" : "ready");
}

} // namespace concordia::discussion
