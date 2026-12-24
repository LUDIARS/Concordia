// Domain: gen5-flow
// @spec Gen5 ループの送り手 (段階・周回・振り分け・中継・再試遊) / Actio のタスクを Cc が実装させる (CC-GEN5-DRIVE-09)
#include "gen5/implement_job.hpp"

#include "gen5/keys.hpp"
#include "gen5/steps.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::gen5 {

namespace {

constexpr long long kSummaryMax = 1900;

std::string slice_summary(const std::string& text) { return lapilli::text::js_slice(text, 0, kSummaryMax); }

bool is_space_ascii(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

struct Progress {
	std::optional<std::string> task_id;
	std::int64_t submitted_at = 0;
};

Progress read_progress(const std::optional<std::string>& payload) {
	Progress progress;
	if (!payload) return progress;
	const auto value = lapilli::json::try_parse(*payload);
	if (!value || !value->is_object()) return progress;
	if (const auto it = value->find("distributedTaskId"); it != value->end() && it->is_string()) progress.task_id = it->get<std::string>();
	if (const auto it = value->find("submittedAt"); it != value->end() && it->is_number_integer()) progress.submitted_at = it->get<std::int64_t>();
	return progress;
}

std::string write_progress(const std::optional<std::string>& actio_task_id, const std::string& branch, const Progress& progress) {
	lapilli::Json value = lapilli::Json::object();
	value["taskId"] = actio_task_id ? lapilli::Json(*actio_task_id) : lapilli::Json(nullptr);
	value["branch"] = branch;
	if (progress.task_id) value["distributedTaskId"] = *progress.task_id;
	value["submittedAt"] = progress.submitted_at;
	return lapilli::json::stringify(value);
}

} // namespace

std::optional<std::string> read_actio_task_id(const std::string& summary) {
	static const std::string prefix = "Actio にタスクを作りました (";
	if (!lapilli::text::starts_with(summary, prefix)) return std::nullopt;
	std::size_t end = prefix.size();
	while (end < summary.size() && summary[end] != ')' && !is_space_ascii(summary[end])) ++end;
	if (end == prefix.size() || end >= summary.size() || summary[end] != ')') return std::nullopt;
	return summary.substr(prefix.size(), end - prefix.size());
}

std::string implement_branch(const std::string& origin_key) { return "gen5/implement-" + gen5_digest(origin_key).substr(0, 12); }

std::string implement_brief(const std::string& project_code, const std::optional<std::string>& actio_task_id,
	const std::string& summary, const std::optional<std::string>& target, const std::string& branch) {
	std::string out = "Gen5 ループのステップ 7: Concordia が Actio に作ったタスクを実装してください (対象プロジェクト " + project_code +
		"、 作業ブランチ " + branch + ")。\n";
	out += "作業ブランチ " + branch + " を作ってそこにコミットしてください。 main への push・マージはしないでください。\n";
	out += "終わったら、 何をしたかと残っていることを短くまとめてください。\n\n";
	out += "- Actio のタスク: " + actio_task_id.value_or("(ID 不明)") + "\n";
	out += "- タスクの記録: " + summary;
	if (target) out += "\n- 対象: " + *target;
	return out;
}

ImplementJob::ImplementJob(ImplementJobDeps deps) : deps_(std::move(deps)) {}

void ImplementJob::record(const EnabledProject& project, const std::string& kind, const std::string& origin_key,
	const std::optional<std::string>& target, const std::string& summary, const std::string& suffix) {
	EventInput input;
	input.event_key = gen5_event_key(kind, origin_key, suffix);
	input.kind = kind;
	input.project_code = project.code;
	input.target_key = target;
	input.origin = "system";
	input.summary = slice_summary(summary);
	deps_.writer->record(input);
}

JobOutcome ImplementJob::run(const Job& job, const EnabledProject& project) {
	const auto origin = deps_.ledger->find_event(job.origin_key);
	if (!origin) return JobOutcome::failed("元の Actio のタスクの記録が変更列にありません");
	const auto actio_task_id = read_actio_task_id(origin->summary);
	const std::string branch = implement_branch(origin->event_key);
	auto progress = read_progress(job.payload);
	const std::int64_t now = deps_.now();
	const std::string label = branch + (actio_task_id ? "、 Actio " + *actio_task_id : "");

	std::optional<DistributedTaskStatus> status;
	if (progress.task_id) status = deps_.tasks->status(*progress.task_id);
	if (!status) {
		//まだ積んでいないか、台帳が消えた。積み直したら新しい ID の記録を残す (suffix で区別する)
		DistributedTaskRequest request;
		request.project = project.code;
		request.provider = deps_.provider;
		request.brief = implement_brief(project.code, actio_task_id, origin->summary, origin->target_key, branch);
		const bool resubmitted = progress.task_id.has_value();
		progress.task_id = deps_.tasks->submit(request);
		progress.submitted_at = now;
		record(project, kImplementStartedKind, origin->event_key, origin->target_key,
			std::string(resubmitted ? "実装を配分に積み直しました (" : "実装を配分に出しました (") + label + ")",
			resubmitted ? *progress.task_id : std::string());
		return JobOutcome::retry("waiting_for_runner", kImplementPollMs, false, {true, write_progress(actio_task_id, branch, progress)});
	}

	const PayloadPatch payload{true, write_progress(actio_task_id, branch, progress)};
	switch (status->state) {
	case DistributedTaskStatus::State::Pending:
		if (now - progress.submitted_at >= kImplementWaitMaxMs) {
			record(project, kImplementFailedKind, origin->event_key, origin->target_key,
				"実装が 24 時間のうちに終わりませんでした (" + label + ")");
			return JobOutcome::failed("not finished within 24 hours", payload);
		}
		return JobOutcome::retry("waiting_for_runner", kImplementPollMs, false, payload);
	case DistributedTaskStatus::State::Done:
		record(project, kImplementFinishedKind, origin->event_key, origin->target_key,
			"実装が済みました (" + label + "): " + status->summary);
		return JobOutcome::done(payload);
	case DistributedTaskStatus::State::Refused:
		record(project, kImplementRefusedKind, origin->event_key, origin->target_key,
			"実装は精査で止まりました (" + label + "): " + status->summary);
		return JobOutcome::failed(status->summary.empty() ? "refused" : status->summary, payload);
	case DistributedTaskStatus::State::Failed:
		break;
	}
	record(project, kImplementFailedKind, origin->event_key, origin->target_key, "実装が失敗しました (" + label + "): " + status->summary);
	return JobOutcome::failed(status->summary.empty() ? "failed" : status->summary, payload);
}

} // namespace concordia::gen5
