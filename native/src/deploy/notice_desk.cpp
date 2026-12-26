// Domain: service-deployed-notify
#include "deploy/notice_desk.hpp"

#include <algorithm>
#include <utility>

namespace concordia::deploy {

using lapilli::Json;
using Clock = std::chrono::steady_clock;

namespace {

Json targets_only(const std::vector<DeliveryResult>& results) {
	Json out = Json::array();
	for (const auto& result : results) out.push_back(target_json(result.target));
	return out;
}

} // namespace

bool is_notice(const std::string& kind, const Json& body) {
	if (kind == kDeployedNotice) return parse_service_deployed(body).has_value();
	if (kind == kReleaseNotice) return parse_release_published(body).has_value();
	return kind == kPackageNotice && parse_package_updates(body).has_value();
}

std::optional<NoticeAnswer> run_notice(DeployNoticeRuntime& runtime, const std::string& kind, const Json& body, const std::function<void(const std::string&)>& log) {
	const auto tell = [&log](const std::string& message, const Json& detail) {
		if (log) log(message + " " + detail.dump());
	};
	if (kind == kDeployedNotice) {
		const auto event = parse_service_deployed(body);
		if (!event) return std::nullopt;
		const auto outcome = runtime.service_deployed(*event);
		const bool left = !outcome.results.failed.empty();
		tell(left ? "service.deployed delivery partially failed" : "service.deployed delivery completed",
			Json{{"code", event->code}, {"currentHash", event->current_hash}, {"delivered", delivery_results_json(outcome.results.delivered)},
				{"failed", delivery_results_json(outcome.results.failed)}});
		return NoticeAnswer{outcome.duplicate ? 200 : 202, deployment_outcome_json(outcome), left};
	}
	if (kind == kReleaseNotice) {
		const auto event = parse_release_published(body);
		if (!event) return std::nullopt;
		const auto outcome = runtime.release_published(*event);
		const bool left = !outcome.results.failed.empty();
		tell(left ? "release-published delivery failed" : outcome.unconfigured ? "release-published delivery skipped because no destination is configured" : "release-published delivery completed",
			Json{{"repository", event->repository}, {"tag", event->tag}, {"duplicate", outcome.duplicate}, {"unconfigured", outcome.unconfigured},
				{"delivered", targets_only(outcome.results.delivered)}, {"failed", delivery_results_json(outcome.results.failed)}});
		return NoticeAnswer{outcome.duplicate ? 200 : 202, release_outcome_json(outcome), left};
	}
	const auto event = kind == kPackageNotice ? parse_package_updates(body) : std::nullopt;
	if (!event) return std::nullopt;
	const auto outcome = runtime.package_updates(*event);
	const auto result = package_outcome_json(outcome);
	const bool left = !outcome.failed.empty();
	tell(left ? "package-updates delivery partially failed" : "package-updates delivery completed",
		Json{{"runId", event->run_id}, {"messages", event->messages.size()}, {"delivered", outcome.delivered}, {"failed", result.at("failed")}, {"duplicate", outcome.duplicate}});
	return NoticeAnswer{202, result, left};
}

struct NoticeDesk::Job {
	DeployLedgers::InboxNotice kept;
	Json body;
	Clock::time_point due;
	bool answered = false;	//「受け付けた」と答えた (待っている人がいない)
	bool done = false;
	std::optional<NoticeAnswer> answer;
};

NoticeDesk::NoticeDesk(NoticeDeskOptions options, DeployLedgers* ledgers, std::function<std::int64_t()> now_ms, Run run, std::function<void(const std::string&)> log)
	: options_(options), ledgers_(ledgers), now_ms_(std::move(now_ms)), run_(std::move(run)), log_(std::move(log)) {
	for (std::size_t i = 0; i < options_.threads; ++i) threads_.emplace_back([this] { work(); });
}

NoticeDesk::~NoticeDesk() { stop(); }

std::optional<NoticeAnswer> NoticeDesk::submit(const std::string& kind, const Json& body) {
	const auto job = std::make_shared<Job>();
	job->kept = ledgers_->keep_notice(kind, body.dump());
	job->body = body;
	push(job);
	std::unique_lock lock(mutex_);
	changed_.wait_for(lock, options_.wait, [&] { return job->done || stopping_; });
	job->answered = !job->done;
	return job->answer;
}

void NoticeDesk::resume() {
	for (auto& kept : ledgers_->kept_notices()) {
		auto body = lapilli::json::try_parse(kept.body);
		if (!body || kept.received_at < now_ms_() - options_.keep_ms) {
			if (log_) log_("deploy notice dropped: " + kept.kind + " is too old");
			ledgers_->drop_notice(kept.id);
			continue;
		}
		const auto job = std::make_shared<Job>();
		job->kept = std::move(kept);
		job->body = std::move(*body);
		job->answered = true;
		push(job);
	}
}

void NoticeDesk::push(const std::shared_ptr<Job>& job) {
	{
		const std::lock_guard lock(mutex_);
		waiting_.push_back(job);
	}
	changed_.notify_all();
}

void NoticeDesk::work() {
	std::unique_lock lock(mutex_);
	while (!stopping_) {
		const auto next = std::ranges::min_element(waiting_, {}, &Job::due);
		if (next == waiting_.end()) {
			changed_.wait(lock);
			continue;
		}
		if ((*next)->due > Clock::now()) {
			changed_.wait_until(lock, Clock::time_point((*next)->due));
			continue;
		}
		const auto job = *next;
		waiting_.erase(next);
		lock.unlock();
		deliver(job);
		lock.lock();
	}
}

void NoticeDesk::deliver(const std::shared_ptr<Job>& job) {
	std::optional<NoticeAnswer> answer;
	try {
		answer = run_(job->kept.kind, job->body);
	} catch (const std::exception& error) {
		if (log_) log_("deploy event " + job->kept.kind + " failed: " + error.what());
		answer = NoticeAnswer{500, Json{{"error", "internal_error"}}, true};
	}
	bool again = false;
	{
		const std::lock_guard lock(mutex_);
		job->done = true;
		job->answer = answer;
		again = job->answered && answer && answer->left && std::cmp_less(job->kept.retries, options_.retry_after.size());
	}
	changed_.notify_all();
	try {
		if (!again) return ledgers_->drop_notice(job->kept.id);
		ledgers_->count_notice_retry(job->kept.id);
	} catch (const std::exception& error) {
		//控えが残っても、次の起動で送り直すだけ。届いた宛先には、宛先の控えがあるので二度出ない
		if (log_) log_(std::string("deploy notice inbox: ") + error.what());
		return;
	}
	job->due = Clock::now() + options_.retry_after[static_cast<std::size_t>(job->kept.retries++)];
	push(job);
}

void NoticeDesk::stop() {
	std::vector<std::jthread> threads;
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
		threads.swap(threads_);
	}
	changed_.notify_all();
	threads.clear();
}

} // namespace concordia::deploy
