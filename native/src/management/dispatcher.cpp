// Domain: management
#include "management/dispatcher.hpp"

#include "management/breaker.hpp"

#include <lapilli/text.hpp>

namespace concordia::management {

namespace {

using federation::AssignmentState;

std::string text(const Json& row, const char* column) { return row.at(column).get<std::string>(); }
std::string label(const Json& request) { return "依頼 " + text(request, "request_key"); }

//ランナーの結果 (無ければ精査の理由) の要約
std::string summary_of(const federation::TaskView& task) {
	const auto summary = task.result ? task.result->summary : task.verdict ? task.verdict->reason : std::string();
	return lapilli::text::js_slice(summary, 0, static_cast<long long>(kSummaryLimit));
}

} // namespace

std::string launch_brief(const Json& request, const Json& mission) {
	std::string out = "[CDGD マネジメント依頼] 任務「" + text(mission, "name") + "」から Cc 経由で配られました。\n"
					  "この依頼は AI (dots) の判断による依頼です。人間の承認・正式採用ではありません。\n"
					  "テスト・サービス再起動・マージ・正式採用は、通常どおり人間の許可範囲と審査経路に従ってください。\n\n";
	out += "依頼ID: " + text(request, "id") + " (request_key: " + text(request, "request_key") + ")\n";
	out += "種別: " + text(request, "kind") + "\n";
	out += "対象: " + text(request, "project_code") + " / " + text(request, "target_key") + "\n";
	out += "目的: " + text(request, "purpose") + "\n";
	out += "完了条件: " + text(request, "completion_criteria") + "\n";
	out += "判断理由: " + text(request, "rationale") + "\n";
	out += "任務の目標: " + text(mission, "goal") + "\n\n";
	return out + "作業が終わったら、何をして何が残ったかの要約と、参照 (PR・議論・仕様の URL) を結果に書いてください。\n記録は受入待ちになるだけで、完了扱いにはなりません。";
}

void Dispatcher::reconcile(const Json& request) {
	const bool started = request.at("state") == "dispatched";
	const auto task_id = org::text_of(request, "spawn_id");
	const auto task = task_id && ports_.get ? ports_.get(*task_id) : std::nullopt;
	const auto stop = [&](const std::string& error) {
		if (started) {
			service_.advance(request, Json{{"state", "execution_finished"}, {"error", error}}, "request_execution_finished", label(request) + " の作業が終わりました (成果は未確認)");
		} else {
			service_.launch_failed(request, error, label(request) + " の起動に失敗しました");
		}
	};
	if (!task) return stop("タスク台帳に見つかりません (Cc の再起動などで台帳が空になりました)");
	switch (task->state) {
	case AssignmentState::Queued: return;
	case AssignmentState::Leased:
		if (started || !task->runner_id) return;
		service_.advance(request, Json{{"state", "dispatched"}, {"session_id", *task->runner_id}, {"error", nullptr}}, "request_dispatched",
			label(request) + " をランナー " + *task->runner_id + " が受け取りました");
		return;
	case AssignmentState::Done: {
		const auto refs = task->result && task->result->result_url ? Json::array({*task->result->result_url}) : Json::array();
		service_.advance(request, Json{{"state", "outcome_recorded"}, {"outcome_summary", summary_of(*task)}, {"outcome_refs", refs}}, "request_outcome_recorded",
			label(request) + " の成果が記録されました (受入待ち)");
		return;
	}
	case AssignmentState::Failed: return stop("ランナーが失敗しました: " + summary_of(*task));
	case AssignmentState::NeedsHuman: return stop("人の判断が要ります: " + summary_of(*task));
	case AssignmentState::Rejected: return stop("精査で断られました: " + summary_of(*task));
	}
}

void Dispatcher::launch_next() {
	if (!ports_.submit) return;
	const auto claimed = service_.claim_next();
	if (!claimed) return;
	const auto& request = claimed->at("request");
	federation::SubmitTaskInput input;
	input.project = text(request, "project_code");
	input.provider = "claude";
	input.untrusted_input = true;
	input.brief = launch_brief(request, claimed->at("mission"));
	std::string task_id;
	try {
		task_id = ports_.submit(input);
	} catch (const std::exception& error) {
		service_.launch_failed(request, error.what(), label(request) + " の起動に失敗しました");
		return;
	}
	service_.advance(request, Json{{"spawn_id", task_id}}, "request_launching", label(request) + " をタスク台帳に積みました (受け取り待ち)");
}

void Dispatcher::flush_alert() {
	if (!ports_.post_alert) return;
	const auto alert = service_.with_breaker([](org::Tx& tx, std::int64_t) { return breaker::next_alert(tx); });
	if (!alert || !ports_.post_alert(alert->text)) return;
	service_.with_breaker([&](org::Tx& tx, std::int64_t now) {
		breaker::mark_alert_delivered(tx, alert->id, now);
		return true;
	});
}

void Dispatcher::tick() {
	const auto guarded = [&](const auto& step) {
		try {
			step();
		} catch (const std::exception& error) {
			if (ports_.log) ports_.log(std::string("management dispatch failed: ") + error.what());
		}
	};
	guarded([&] {
		for (const auto& request : service_.in_flight()) guarded([&] { reconcile(request); });
	});
	guarded([&] { launch_next(); });
	guarded([&] { flush_alert(); });
}

} // namespace concordia::management
