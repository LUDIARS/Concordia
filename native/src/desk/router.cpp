// Domain: request-desk
#include "desk/router.hpp"

namespace concordia::desk {

DeskRouter::DeskRouter(DeskRepository& repo, DeskRouterPorts ports) : repo_(repo), ports_(std::move(ports)) {}

std::optional<DeskRequest> DeskRouter::update(const DeskRequest& request, const DeskRequestPatch& patch) {
	auto next = repo_.transition(request, patch, ports_.now());
	if (next && (next->state != request.state || next->task_reference != request.task_reference || next->routing_issue != request.routing_issue ||
					next->delivery != request.delivery || next->spawn_id != request.spawn_id)) {
		if (ports_.on_change) {
			try {
				ports_.on_change(*next);
			} catch (const std::exception& error) {
				if (ports_.log) ports_.log(std::string("desk change notice failed: ") + error.what());
			}
		}
	}
	return next;
}

bool DeskRouter::tick() {
	const auto request = repo_.due_for_routing(ports_.now());
	if (!request) return false;
	try {
		route(*request);
	} catch (const std::exception& error) {
		if (ports_.log) ports_.log("desk routing failed request=" + request->id + ": " + error.what());
		if (const auto current = repo_.find(request->id)) {
			DeskRequestPatch patch;
			patch.error = current->routing_issue ? current->error : std::optional<std::string>(std::string(kUnreachableError));
			patch.retry_at = ports_.now() + kDeskPollMs;
			update(*current, patch);
		}
	}
	return true;
}

void DeskRouter::route(const DeskRequest& request) {
	const auto projects = ports_.projects ? ports_.projects() : std::vector<DeskProject>{};
	std::optional<DeskProject> project;
	if (request.project_code) {
		for (const auto& candidate : projects) {
			if (candidate.code == *request.project_code) project = candidate;
		}
	} else {
		project = resolve_desk_project(request.body, projects, request.requested_project);
	}
	if (!project || (request.routing_repo && *request.routing_repo != project->repo_path)) {
		DeskRequestPatch patch;
		patch.routing_issue = std::optional<std::string>(request.task_reference || request.routing_repo ? "delivery" : "project");
		patch.error = std::optional<std::string>(request.routing_repo ? "登録済みプロジェクトが変わりました。元の登録を確認してください。" : "依頼の対象プロジェクトを選ぶ");
		update(request, patch);
		return;
	}
	auto current = std::optional<DeskRequest>(request);
	if (!request.routing_repo) {
		DeskRequestPatch patch;
		patch.project_code = std::optional<std::string>(project->code);
		patch.routing_repo = std::optional<std::string>(project->repo_path);
		current = update(request, patch);
		if (!current) return;
	}
	if (ports_.delivery == DeskDelivery::muse) {
		//Muse 配線: Actio 必須を外し、指令キューへ直接積む。trusted でない依頼は Muse へ流さない
		//(台帳配線の untrusted_input のような受け手の絞り込みが指令キューには無いため)。
		//routing_issue=delivery で止めると due_for_routing から外れ、カードで人の確認に回る
		if (!current->requester_trusted) {
			if (current->routing_issue != "delivery" || current->delivery) {
				DeskRequestPatch patch;
				patch.routing_issue = std::optional<std::string>("delivery");
				patch.delivery = std::optional<std::string>();
				patch.delivery_at = std::optional<std::int64_t>();
				patch.error = std::optional<std::string>(
					"持ち主からの依頼ではないため、Muse へは流しません (CONCORDIA_DESK_DELIVERY=muse)。内容を確かめて、必要なら持ち主が依頼し直してください。");
				update(*current, patch);
			}
			return;
		}
		if (!current->spawn_id) {
			const auto instruction_id = ports_.muse_submit(*current, *project);
			const auto now = ports_.now();
			DeskRequestPatch patch;
			patch.state = DeskState::launching;
			patch.spawn_id = std::optional<std::string>(instruction_id);
			patch.delivery = std::optional<std::string>("sent");
			patch.delivery_at = std::optional<std::int64_t>(now);
			patch.error = std::optional<std::string>();
			patch.retry_at = now + kDeskWaitMs;
			if (!update(*current, patch) && ports_.log) {
				ports_.log("desk request changed while queued for muse request=" + current->id + " instruction=" + instruction_id);
			}
			return;
		}
		const auto snapshot = ports_.muse_get ? ports_.muse_get(*current->spawn_id) : std::nullopt;
		if (const auto patch = decide_muse_step(*current, snapshot, ports_.now())) update(*current, *patch);
		return;
	}
	if (!current->task_reference) {
		const auto reference = ports_.create_task(*current, *project);
		DeskRequestPatch patch;
		patch.task_reference = std::optional<std::string>(reference);
		patch.error = std::optional<std::string>();
		current = update(*current, patch);
		if (!current) return;
	} else {
		const auto status = ports_.task_status(*project, *current->task_reference);
		if (status == "done" || status == "cancelled") {
			DeskRequestPatch patch;
			patch.state = DeskState::finished;
			patch.routing_issue = std::optional<std::string>();
			patch.error = std::optional<std::string>();
			update(*current, patch);
			return;
		}
	}
	const bool has_ledger = ports_.ledger_submit && ports_.ledger_get;
	if (!current->spawn_id) {
		if (!has_ledger) {
			DeskRequestPatch patch;
			if (current->error != std::optional<std::string>(std::string(kNoLedgerError))) patch.error = std::optional<std::string>(std::string(kNoLedgerError));
			patch.retry_at = ports_.now() + kDeskPollMs;
			update(*current, patch);
			return;
		}
		LedgerSubmission submission;
		submission.project = project->code;
		submission.provider = current->provider;
		submission.untrusted_input = !current->requester_trusted;
		submission.brief = desk_ledger_brief(*current, *project);
		const auto task_id = ports_.ledger_submit(submission);
		const auto now = ports_.now();
		DeskRequestPatch patch;
		patch.state = DeskState::launching;
		patch.spawn_id = std::optional<std::string>(task_id);
		patch.delivery = std::optional<std::string>("sent");
		patch.delivery_at = std::optional<std::int64_t>(now);
		patch.error = std::optional<std::string>();
		patch.retry_at = now + kDeskWaitMs;
		if (!update(*current, patch) && ports_.log) ports_.log("desk request changed while queued on the ledger request=" + current->id + " task=" + task_id);
		return;
	}
	const auto snapshot = has_ledger ? ports_.ledger_get(*current->spawn_id) : std::nullopt;
	if (const auto patch = decide_ledger_step(*current, snapshot, ports_.now())) update(*current, *patch);
}

} // namespace concordia::desk
