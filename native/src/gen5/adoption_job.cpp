// Domain: gen5-flow
// @spec Gen5 ループの送り手 (段階・周回・振り分け・中継・再試遊) / 採用から Actio のタスク (CC-GEN5-DRIVE-05)
// 採用のジョブ (TS 版 adoption-job.ts の写し)。説明は adoption_job.hpp。
#include "gen5/adoption_job.hpp"

#include "gen5/keys.hpp"
#include "gen5/steps.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::gen5 {

namespace {
constexpr long long kTitleMax = 200;
constexpr long long kSummaryMax = 1900;
} // namespace

AdoptionJob::AdoptionJob(AdoptionJobDeps deps) : deps_(deps) {}

JobOutcome AdoptionJob::run(const Job& job, const EnabledProject& project) {
	const auto origin = deps_.ledger->find_event(job.origin_key);
	if (!origin) return JobOutcome::failed("元の採用の記録が変更列にありません");
	const auto title = lapilli::text::js_slice("採用: " + origin->summary, 0, kTitleMax);
	std::string description = "Conflux で採用された試作を実装する (Gen5 ステップ 6、 Cc が採用の記録から作成)。\n\n- 採用の記録: "
		+ origin->summary + "\n- 変更列の event_key: " + origin->event_key;
	if (origin->target_key && !origin->target_key->empty()) description += "\n- 対象: " + *origin->target_key;
	if (origin->ref_url && !origin->ref_url->empty()) description += "\n- 参照: " + *origin->ref_url;
	const auto result = deps_.actio->create(project, ActioTaskInput{"gen5-adoption-" + gen5_digest(origin->event_key), title, description});
	if (result.ok) {
		EventInput input;
		input.event_key = gen5_event_key(kActioTaskKind, origin->event_key);
		input.kind = kActioTaskKind;
		input.project_code = project.code;
		input.target_key = origin->target_key;
		input.origin = "system";
		input.summary = lapilli::text::js_slice("Actio にタスクを作りました (" + result.task_id + "): " + title, 0, kSummaryMax);
		deps_.writer->record(input);
		lapilli::Json payload = lapilli::Json::object();
		payload["taskId"] = result.task_id;
		return JobOutcome::done(PayloadPatch{true, lapilli::json::stringify(payload)});
	}
	const int attempts = job.attempts + 1;
	if (result.retryable && attempts < kAdoptionMaxAttempts) {
		return JobOutcome::retry(result.reason, transport_retry_delay(attempts), true);
	}
	EventInput input;
	input.event_key = gen5_event_key(kActioTaskFailedKind, origin->event_key);
	input.kind = kActioTaskFailedKind;
	input.project_code = project.code;
	input.target_key = origin->target_key;
	input.origin = "system";
	input.summary = lapilli::text::js_slice("Actio のタスクを作れませんでした: " + result.reason, 0, kSummaryMax);
	deps_.writer->record(input);
	return JobOutcome::failed(result.reason);
}

} // namespace concordia::gen5
