// Domain: gen5-flow
#include "gen5/driver.hpp"

#include "gen5/keys.hpp"
#include "gen5/review.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <exception>

namespace concordia::gen5 {

namespace {

constexpr std::size_t kSummaryMax = 1900;

std::string clip(std::string_view text) {
	if (lapilli::text::js_length(text) <= kSummaryMax) return std::string(text);
	return lapilli::text::js_slice(text, 0, static_cast<long long>(kSummaryMax) - 1) + "\xE2\x80\xA6";
}

} // namespace

std::string proposal_summary(std::string_view origin_summary) {
	return clip(std::string("改善提案を受け付け、 振り分けに回しました: ") + std::string(origin_summary));
}

Driver::Driver(DriverDeps deps) : deps_(std::move(deps)) {
	thread_ = std::thread([this] { loop(); });
}

Driver::~Driver() { stop(); }

void Driver::stop() {
	{
		std::lock_guard lock(mutex_);
		if (stopped_) return;
		stopped_ = true;
	}
	cv_.notify_all();
	if (thread_.joinable()) thread_.join();
	idle_cv_.notify_all();
}

void Driver::idle() {
	std::unique_lock lock(mutex_);
	idle_cv_.wait(lock, [this] { return (queue_.empty() && !busy_) || stopped_; });
}

void Driver::enqueue(const char* label, std::function<void()> work) {
	{
		std::lock_guard lock(mutex_);
		if (stopped_) return;
		queue_.emplace_back(label, std::move(work));
	}
	cv_.notify_all();
}

void Driver::loop() {
	while (true) {
		std::pair<const char*, std::function<void()>> item;
		{
			std::unique_lock lock(mutex_);
			cv_.wait(lock, [this] { return stopped_ || !queue_.empty(); });
			//止めるときは積んだ分を処理し終えてから
			if (queue_.empty()) return;
			item = std::move(queue_.front());
			queue_.pop_front();
			busy_ = true;
		}
		try {
			item.second();
		} catch (const std::exception& e) {
			deps_.warn(std::string("gen5 driver observation failed (") + item.first + "): " + e.what());
		}
		{
			std::lock_guard lock(mutex_);
			busy_ = false;
		}
		idle_cv_.notify_all();
	}
}

void Driver::on_event(ObservedEvent event) {
	enqueue("event", [this, event = std::move(event)] { handle_event(event); });
}

void Driver::on_merge_return(MergeReturnRecord record) {
	enqueue("merge-return", [this, record = std::move(record)] { handle_merge_return(record); });
}

void Driver::on_review_submitted(SubmittedReview review) {
	enqueue("review-submitted", [this, review = std::move(review)] { handle_review_submitted(review); });
}

void Driver::on_revisor_notice(std::optional<std::string> source, std::string text, std::int64_t ts) {
	const auto verdict = read_review_verdict(source ? std::optional<std::string_view>(*source) : std::nullopt, text);
	if (!verdict) return;
	enqueue("review-verdict", [this, verdict = *verdict, ts] {
		const auto project = deps_.projects->by_repository(verdict.repository);
		if (!project) return;
		const char* kind_name = verdict.kind == RevisorTerminalKind::Merged ? "merged"
			: verdict.kind == RevisorTerminalKind::BypassMerged ? "bypass_merged"
			: verdict.kind == RevisorTerminalKind::Failed ? "failed" : "action_required";
		EventInput input;
		input.event_key = gen5_event_key(kReviewVerdictKind, verdict.repository + "#" + std::to_string(verdict.number),
			std::string(kind_name) + ":" + std::to_string(ts));
		input.kind = kReviewVerdictKind;
		input.project_code = project->code;
		input.summary = review_verdict_summary(verdict);
		deps_.writer->record(input);
	});
}

void Driver::handle_event(const ObservedEvent& event) {
	const auto project = deps_.projects->by_code(event.project_code);
	if (!project) return;
	deps_.tracker->observe({event.event_key, project->code, event.source, event.kind});
	const std::string key = event.source + ":" + event.kind;
	if (key == "di:improvement_proposal") {
		EventInput input;
		input.event_key = gen5_event_key(kProposalKind, event.event_key);
		input.kind = kProposalKind;
		input.project_code = project->code;
		input.target_key = event.target_key;
		input.summary = proposal_summary(event.summary);
		deps_.writer->record(input);
		add_job(JobKind::Proposal, project->code, event.event_key);
	} else if (key == "cf:adoption") {
		add_job(JobKind::Adoption, project->code, event.event_key);
	} else if (key == std::string(kCcSource) + ":" + kActioTaskKind) {
		//Cc が Actio に作ったタスクは Cc が実装させる (D21・D28、CC-GEN5-DRIVE-09)
		add_job(JobKind::Implement, project->code, event.event_key);
	}
}

void Driver::handle_merge_return(const MergeReturnRecord& record) {
	const auto project = deps_.projects->by_code(record.project_code);
	if (!project) return;
	const std::string kind = record.status == "queued" ? "queued" : "observed";
	deps_.tracker->observe({merge_return_origin_key(record.observation_key, record.status), project->code, kMergeReturnSource, kind});
	if (kind != "queued" || !project->config.replay) return;
	lapilli::Json payload = lapilli::Json::object();
	payload["merge_commit_sha"] = record.merge_commit_sha;
	payload["branch"] = record.branch;
	add_job(JobKind::Replay, project->code, project->code + ":" + record.merge_commit_sha, lapilli::json::stringify(payload));
}

void Driver::handle_review_submitted(const SubmittedReview& review) {
	const auto project = deps_.projects->by_repository(review.repository);
	if (!project) return;
	EventInput input;
	input.event_key = gen5_event_key(kReviewStartedKind, review.id, review.head_sha.value_or(std::to_string(deps_.now())));
	input.kind = kReviewStartedKind;
	input.project_code = project->code;
	input.summary = "Revisor へローカル PR を提出しました: " + review.repository + "#" + std::to_string(review.number) + " (" + review.head_ref + ")";
	deps_.writer->record(input);
}

void Driver::add_job(JobKind kind, const std::string& project_code, const std::string& origin_key, std::optional<std::string> payload) {
	NewJob job{gen5_job_key(kind, origin_key), kind, project_code, origin_key, std::move(payload)};
	if (deps_.jobs->enqueue(job, deps_.now())) deps_.wake();
}

} // namespace concordia::gen5
