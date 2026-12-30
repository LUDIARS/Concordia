// Domain: team-discussion-conversation
#include "discussion/facilitator.hpp"

#include "shared/narrow.hpp"

#include <algorithm>

namespace concordia::discussion {

namespace {

constexpr std::int64_t kRetryMs = 30'000;
constexpr std::size_t kMaxWaiting = 8;	//委託で同時に待つ数。画像を持ったまま待つので限る

} // namespace

void Facilitator::tick() {
	if (stopping_) return;
	if (!recovered_) {
		recovered_ = true;
		try {
			store_.recover(ports_.delegated);
			if (ports_.delegated) resuming_ = store_.running();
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
	for (std::size_t i = 0; i < waiting_.size(); ++i) {
		if (receive_evaluation(i)) return;
	}
	if (resume()) return;
	const bool full = waiting_.size() >= (ports_.delegated ? kMaxWaiting : 1);
	const auto now = ports_.now();
	const auto jobs = store_.candidates();
	const auto job = std::find_if(jobs.begin(), jobs.end(), [&](const Candidate& candidate) {
		if (!ports_.owns_team(candidate.team_id) || !ports_.history_ready(candidate.team_id)) return false;
		if (!candidate.ready) return !full && is_quiet(candidate.last_post_at, now);
		const auto retry = retry_after_.find(candidate.channel_id);
		return retry == retry_after_.end() || retry->second <= now;
	});
	if (job == jobs.end()) return;
	retry_after_.erase(job->channel_id);
	if (job->ready) deliver(*job);
	else evaluate(*job);
}

void Facilitator::evaluate(const Candidate& job) {
	if (store_.claim(job)) ask(job);
}

bool Facilitator::resume() {
	if (resuming_.empty() || waiting_.size() >= kMaxWaiting) return false;
	const auto job = std::move(resuming_.front());
	resuming_.erase(resuming_.begin());
	ask(job);
	return true;
}

void Facilitator::ask(const Candidate& job) {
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
	waiting_.push_back(std::move(evaluation));
	receive_evaluation(waiting_.size() - 1);
}

bool Facilitator::receive_evaluation(std::size_t index) {
	const auto& asked = waiting_[index];
	std::optional<RunResult> result;
	try {
		result = ports_.run(asked.key, asked.prompt, asked.images);
		if (!result) return false;
	} catch (const std::exception&) {
		result.emplace();
	}
	const auto job = asked.job;
	waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(index));
	const auto decision = parse_decision(result->text, result->ok && !stopping_ && ports_.owns_team(job.team_id));
	store_.save_decision(job, decision);
	if (!decision) ports_.warn("team discussion evaluation failed for channel " + job.channel_id);
	return true;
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
