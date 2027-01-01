// Domain: federation
#include "federation/task_ledger.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <limits>
#include <stdexcept>

namespace concordia::federation {

namespace {

//配った貸出が、相手の claim と行き違ったかもしれない間。これより前に送った物は、相手が受け取ってから空きを数えている
constexpr std::int64_t kClaimCrossMs = 10'000;

std::int64_t system_now() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

//もう配らない
bool is_settled(AssignmentState state) { return state != AssignmentState::Queued && state != AssignmentState::Leased; }

} // namespace

TaskLedger::TaskLedger(TaskLedgerDeps deps) : deps_(std::move(deps)) {
	if (!deps_.now) deps_.now = system_now;
	if (!deps_.new_id) deps_.new_id = [](std::string_view prefix) { return std::string(prefix) + "-" + shared::random_uuid(); };
	if (!deps_.is_dedicated_runner) deps_.is_dedicated_runner = [](const std::string&) { return false; };
	for (auto& task : deps_.saved) {
		TaskRow row;
		static_cast<LedgerTask&>(row) = std::move(task);
		//止まっていた間は、延ばす知らせを受けられなかった。持ち主がつなぎ直して延ばすのを、貸出 1 回分だけ待つ
		if (row.record.state == AssignmentState::Leased) row.record.lease_expires_at = deps_.now() + deps_.lease_ms;
		row.order = next_order_++;
		const auto id = row.record.task_id;
		if (row.origin) origins_.emplace(*row.origin, id);
		tasks_.emplace(id, std::move(row));
	}
	deps_.saved.clear();
}

template <class F>
auto TaskLedger::locked(F&& run) {
	std::vector<FinishedAssignment> finished;
	std::set<std::string> changed;
	auto out = [&] {
		std::lock_guard lock(mutex_);
		auto result = std::forward<F>(run)();
		finished.swap(finished_);
		changed.swap(changed_);
		return result;
	}();
	if (observer_) {
		for (const auto& item : finished) observer_(item);
	}
	if (change_observer_) {
		for (const auto& id : changed) change_observer_(id);
	}
	return out;
}

bool TaskLedger::keep(const std::vector<TaskRow*>& rows) {
	const auto now = deps_.now();
	std::vector<const LedgerTask*> tasks;
	for (TaskRow* row : rows) {
		row->updated_at = now;
		tasks.push_back(row);
		changed_.insert(row->record.task_id);
	}
	try {
		if (deps_.save) deps_.save(tasks);
	} catch (const std::exception& error) {
		if (deps_.log) deps_.log(std::string("federation task ledger could not be saved: ") + error.what());
		return false;
	}
	return true;
}

void TaskLedger::prune(std::int64_t now) {
	std::vector<std::string> old;
	for (const auto& [id, row] : tasks_) {
		if (is_settled(row.record.state) && row.updated_at < now - kTaskRetentionMs) old.push_back(id);
	}
	if (old.empty()) return;
	try {
		if (deps_.forget) deps_.forget(old);
	} catch (const std::exception& error) {
		if (deps_.log) deps_.log(std::string("federation task ledger could not be pruned: ") + error.what());
		return;
	}
	for (const auto& id : old) erase(id);
}

bool TaskLedger::is_runner_frame(const Frame& frame) {
	return std::holds_alternative<TaskClaimFrame>(frame) || std::holds_alternative<TaskHeartbeatFrame>(frame)
		|| std::holds_alternative<TaskVerdictFrame>(frame) || std::holds_alternative<TaskResultFrame>(frame);
}

int TaskLedger::active_of(const std::string& runner_id) const {
	int count = 0;
	for (const auto& [id, row] : tasks_) {
		if (row.record.state == AssignmentState::Leased && row.record.runner_id == runner_id) ++count;
	}
	return count;
}

RunnerCapability TaskLedger::capability_of(const RunnerRow& runner) const {
	RunnerCapability cap;
	const int active = active_of(runner.runner_id);
	cap.runner_id = runner.runner_id;
	cap.kind = runner.declared_kind == RunnerKind::OrgDedicated && deps_.is_dedicated_runner(runner.runner_id) ? RunnerKind::OrgDedicated : RunnerKind::Personal;
	cap.connected = runner.connected;
	cap.active = active;
	cap.capacity = active + runner.free;
	cap.providers = runner.providers;
	cap.projects = runner.projects;
	cap.contracts = runner.contracts;
	cap.data_class_max = runner.data_class_max;
	return cap;
}

AssignableTask TaskLedger::assignable_of(const TaskRow& row) {
	return AssignableTask{row.record.task_id, row.stage, row.project, row.provider, row.data_class, row.untrusted_input, row.approval.has_value()};
}

TaskView TaskLedger::view_of(const TaskRow& row) {
	TaskView view;
	view.task_id = row.record.task_id;
	view.state = row.record.state;
	view.stage = row.stage;
	view.project = row.project;
	view.provider = row.provider;
	view.data_class = row.data_class;
	view.untrusted_input = row.untrusted_input;
	if (row.record.state == AssignmentState::Leased) view.runner_id = row.record.runner_id;
	view.lease_expires_at = row.record.lease_expires_at;
	view.attempts = row.record.attempts;
	view.created_at = row.created_at;
	view.verdict = row.verdict;
	view.result = row.result;
	view.result_unknown = row.record.result_unknown;
	if (view.result_unknown) {
		const std::string part = row.stage == TaskStage::Review ? "精査" : "作業";
		view.result = TaskResultView{"unknown", part + "の途中で、受け手 (" + row.record.runner_id.value_or("") + ") の返事が途絶えました。終わったのか途中なのか分からないので、自動では渡し直しません。ブランチと PR を確かめてから、やり直すかを決めてください。", std::nullopt, std::nullopt};
	}
	view.declined_by.assign(row.declined_by.begin(), row.declined_by.end());
	view.approval = row.approval;
	return view;
}

RunnerView TaskLedger::runner_view_of(const RunnerRow& runner) const {
	const auto cap = capability_of(runner);
	return RunnerView{runner.runner_id, cap.kind, runner.declared_kind, runner.connected, cap.active, cap.capacity, runner.providers,
		runner.projects, runner.contracts, runner.data_class_max};
}

//待ち行列のタスクを古い順に、引き受けられるランナーへ貸し出す。ランナーごとに 1 通の task-assign にまとめる
void TaskLedger::dispatch() {
	std::vector<TaskRow*> queued;
	for (auto& [id, row] : tasks_) {
		if (row.record.state == AssignmentState::Queued) queued.push_back(&row);
	}
	std::sort(queued.begin(), queued.end(), [](const TaskRow* a, const TaskRow* b) {
		if (a->created_at != b->created_at) return a->created_at < b->created_at;
		return a->record.task_id < b->record.task_id;
	});
	std::map<std::string, std::vector<TaskRow*>> batches;
	std::vector<std::pair<TaskRow*, TaskRow>> before;	//残せなかったときに戻す
	for (TaskRow* row : queued) {
		std::vector<RunnerCapability> candidates;
		for (const auto& [runner_id, runner] : runners_) {
			if (!row->declined_by.count(runner_id)) candidates.push_back(capability_of(runner));
		}
		const auto chosen = select_runner(assignable_of(*row), candidates);
		if (!chosen) continue;
		const auto next = grant_lease(row->record, {deps_.new_id("asg"), chosen->runner_id, deps_.now(), deps_.lease_ms});
		if (!next) continue;
		before.emplace_back(row, *row);
		row->record = *next;
		row->sent_at = deps_.now();
		auto& runner = runners_.at(chosen->runner_id);
		runner.free = std::max(0, runner.free - 1);
		batches[chosen->runner_id].push_back(row);
	}
	if (before.empty()) return;
	//渡す前に残す。残さずに渡して止まると、次の起動でもう一度渡してしまう
	std::vector<TaskRow*> granted;
	for (const auto& [row, old] : before) granted.push_back(row);
	if (!keep(granted)) {
		for (auto& [row, old] : before) {
			++runners_.at(*row->record.runner_id).free;
			*row = std::move(old);
		}
		return;	//次の見回りでやり直す
	}
	for (auto& [runner_id, batch] : batches) {
		auto& runner = runners_.at(runner_id);
		TaskAssignFrame frame;
		frame.request_id = runner.last_claim_id.empty() ? deps_.new_id("req") : runner.last_claim_id;
		for (const TaskRow* row : batch) {
			frame.assignments.push_back(TaskAssignment{*row->record.assignment_id, row->record.task_id, row->record.lease_expires_at.value_or(deps_.now()),
				contract_for(capability_of(runner).kind), row->stage, row->project, row->provider, row->data_class, row->untrusted_input, row->brief, row->approval});
		}
		//送れなかった貸出は期限切れを待たずに戻す (回数は数えたまま)
		if (!deps_.send(runner_id, frame)) {
			runner.connected = false;
			for (TaskRow* row : batch) row->record = return_undelivered(row->record);
			//残せなければ、DB では貸し出したままになる。次の起動では結果が不明な物として人へ返り、二度は渡らない
			keep(batch);
		}
	}
}

TaskLedger::TaskRow* TaskLedger::find_by_assignment(const std::string& assignment_id) {
	for (auto& [id, row] : tasks_) {
		if (row.record.assignment_id == assignment_id || (row.record.settled && row.record.settled->assignment_id == assignment_id)) return &row;
	}
	return nullptr;
}

void TaskLedger::ack(const std::string& runner_id, const std::string& assignment_id, bool accepted, std::optional<std::string> reason) {
	deps_.send(runner_id, TaskResultAckFrame{assignment_id, accepted, std::move(reason)});
}

void TaskLedger::settle(const std::string& runner_id, const std::string& assignment_id, const ResultInput& result,
	const std::function<void(TaskRow&)>& apply) {
	TaskRow* row = find_by_assignment(assignment_id);
	if (!row) {
		ack(runner_id, assignment_id, false, std::string(name_of(ResultRejectReason::UnknownAssignment)));
		return;
	}
	const auto decision = decide_result(row->record, assignment_id, runner_id, deps_.now(), result);
	if (!decision.accepted) {
		ack(runner_id, assignment_id, false, std::string(name_of(*decision.reason)));
		return;
	}
	if (decision.duplicate) {
		ack(runner_id, assignment_id, true, std::string("duplicate"));
		return;
	}
	const auto old = *row;
	const auto finished = finished_.size();
	row->record = *decision.next;
	apply(*row);
	if (!keep({row})) {
		//受け取ったと答えない。相手は結果を持ち続け、また送ってくる
		*row = old;
		finished_.resize(finished);
		return;
	}
	ack(runner_id, assignment_id, true, std::nullopt);
	dispatch();
}

void TaskLedger::on_claim(const std::string& runner_id, const TaskClaimFrame& frame) {
	const auto& caps = frame.capabilities;
	//行き違い: 相手は精査の結果と claim を続けて送る。結果を見てすぐ配った貸出は、その claim の空きに入っていないので引く。
	//引き過ぎても、空きのある相手は 60 秒ごとに申告し直す
	const auto crossed = std::ranges::count_if(tasks_, [&](const auto& item) {
		const TaskRow& row = item.second;
		return row.record.state == AssignmentState::Leased && row.record.runner_id == runner_id && row.sent_at && deps_.now() - *row.sent_at < kClaimCrossMs;
	});
	const int free = std::max(0, frame.capacity - static_cast<int>(crossed));
	runners_[runner_id] = RunnerRow{runner_id, caps.runner_kind, true, free, caps.providers, caps.projects, caps.contracts,
		caps.data_class_max, frame.request_id};
	const int before = active_of(runner_id);
	dispatch();
	//配るものが無くても空の task-assign で応える (ランナーが待ちを知るため)
	if (active_of(runner_id) == before) deps_.send(runner_id, TaskAssignFrame{frame.request_id, {}});
}

void TaskLedger::on_heartbeat(const std::string& runner_id, const TaskHeartbeatFrame& frame) {
	TaskLeaseFrame reply;
	for (const auto& assignment_id : frame.assignment_ids) {
		TaskRow* row = find_by_assignment(assignment_id);
		std::optional<AssignmentRecord> renewed;
		if (row) renewed = renew_lease(row->record, {assignment_id, runner_id, deps_.now(), deps_.lease_ms});
		if (renewed) {
			row->record = *renewed;
			row->sent_at.reset();	//相手が受け取っている
		}
		reply.leases.push_back({assignment_id, renewed ? renewed->lease_expires_at : std::nullopt});
	}
	if (const auto it = runners_.find(runner_id); it != runners_.end()) it->second.connected = true;
	deps_.send(runner_id, reply);
}

bool TaskLedger::wrong_stage(const std::string& assignment_id, TaskStage expected) {
	const TaskRow* row = find_by_assignment(assignment_id);
	return row && row->stage != expected && row->record.assignment_id == assignment_id && !(row->record.settled && row->record.settled->assignment_id == assignment_id);
}

void TaskLedger::on_verdict(const std::string& runner_id, const TaskVerdictFrame& frame) {
	//作業の段への精査の判定は受けない (受けると、渡した回数が 0 に戻り、同じ作業をもう一度配る)
	if (wrong_stage(frame.assignment_id, TaskStage::Review)) {
		ack(runner_id, frame.assignment_id, false, std::string(name_of(ResultRejectReason::UnknownAssignment)));
		return;
	}
	settle(runner_id, frame.assignment_id, ResultInput::of(frame.verdict), [&frame](TaskRow& row) {
		row.verdict = TaskVerdictView{std::string(name_of(frame.verdict)), frame.reason};
		if (frame.verdict == TaskVerdict::Proceed) row.stage = TaskStage::Work;	//作業の段として配り直す
	});
}

void TaskLedger::on_result(const std::string& runner_id, const TaskResultFrame& frame) {
	settle(runner_id, frame.assignment_id, ResultInput::of(frame.outcome), [&](TaskRow& row) {
		if (frame.outcome == TaskOutcome::Declined) row.declined_by.insert(runner_id);
		row.result = TaskResultView{std::string(name_of(frame.outcome)), frame.summary, frame.result_url, frame.usage};
		if (!observer_) return;
		const auto runner = runners_.find(runner_id);
		const auto kind = runner == runners_.end() ? RunnerKind::Personal : capability_of(runner->second).kind;
		finished_.push_back({frame.assignment_id, runner_id, row.project, row.provider, contract_for(kind), frame.outcome, frame.usage});
	});
}

TaskView TaskLedger::submit(const SubmitTaskInput& input) {
	return locked([&] { return add(input); });
}

void TaskLedger::erase(const std::string& task_id) {
	const auto it = tasks_.find(task_id);
	if (it->second.origin) origins_.erase(*it->second.origin);
	tasks_.erase(it);
}

TaskView TaskLedger::add(const SubmitTaskInput& input) {
	if (input.origin) {
		if (const auto known = origins_.find(*input.origin); known != origins_.end()) return view_of(tasks_.at(known->second));
	}
	TaskRow row;
	row.record = new_assignment_record(deps_.new_id("task"));
	row.stage = input.stage;
	row.project = input.project;
	row.provider = input.provider;
	row.data_class = input.data_class;
	row.untrusted_input = input.untrusted_input;
	row.brief = input.brief;
	row.approval = input.approval;
	row.origin = input.origin;
	row.created_at = deps_.now();
	//受け手が読めない長さは配らない (フレームごと捨てられ、待ち続ける)。積んだ側は、作業の失敗として受け取る
	if (const auto length = lapilli::text::js_length(input.brief); length < 1 || length > kBriefMaxChars) {
		row.record.state = AssignmentState::Failed;
		row.result = TaskResultView{std::string(name_of(TaskOutcome::Failed)), "依頼文が " + std::to_string(length) + " 文字あり、渡せる長さ (1〜" + std::to_string(kBriefMaxChars) +
			" 文字) に収まらないので、作業を始めていません。短くして出し直してください。", std::nullopt, std::nullopt};
	}
	if (!keep({&row})) throw std::runtime_error("the federation task ledger could not be saved");
	row.order = next_order_++;
	const auto task_id = row.record.task_id;
	if (row.origin) origins_.emplace(*row.origin, task_id);
	tasks_.emplace(task_id, std::move(row));
	dispatch();
	return view_of(tasks_.at(task_id));
}

bool TaskLedger::withdraw(const std::string& task_id) {
	return locked([&] { return take_back(task_id); });
}

bool TaskLedger::take_back(const std::string& task_id) {
	const auto it = tasks_.find(task_id);
	if (it == tasks_.end() || it->second.record.state != AssignmentState::Queued) return false;
	const auto& row = it->second;
	const bool untouched = !row.record.assignment_id;
	const bool declined = row.record.settled && row.record.assignment_id == row.record.settled->assignment_id && row.result && row.result->outcome == name_of(TaskOutcome::Declined);
	//送れなかった。期限の切れた貸出は待ちへ戻さないので、待ちにいて返事も無い貸出は、送る前に切れた物だけ
	const bool undelivered = row.record.assignment_id && !(row.record.settled && row.record.assignment_id == row.record.settled->assignment_id);
	if (!untouched && !declined && !undelivered) return false;
	if (deps_.forget) deps_.forget({task_id});
	erase(task_id);
	changed_.insert(task_id);
	return true;
}

std::optional<TaskView> TaskLedger::get(const std::string& task_id) const {
	std::lock_guard lock(mutex_);
	const auto it = tasks_.find(task_id);
	if (it == tasks_.end()) return std::nullopt;
	return view_of(it->second);
}

std::optional<TaskView> TaskLedger::find(const std::string& origin) const {
	std::lock_guard lock(mutex_);
	const auto it = origins_.find(origin);
	return it == origins_.end() ? std::nullopt : std::optional(view_of(tasks_.at(it->second)));
}

std::vector<TaskView> TaskLedger::list() const {
	std::lock_guard lock(mutex_);
	std::vector<const TaskRow*> rows;
	for (const auto& [id, row] : tasks_) rows.push_back(&row);
	std::sort(rows.begin(), rows.end(), [](const TaskRow* a, const TaskRow* b) {
		return a->created_at != b->created_at ? a->created_at < b->created_at : a->order < b->order;
	});
	std::vector<TaskView> out;
	for (const auto* row : rows) out.push_back(view_of(*row));
	return out;
}

std::vector<RunnerView> TaskLedger::runners() const {
	std::lock_guard lock(mutex_);
	std::vector<RunnerView> out;
	for (const auto& [id, runner] : runners_) out.push_back(runner_view_of(runner));	//map なので runner_id の昇順
	return out;
}

std::vector<PendingReason> TaskLedger::pending_reasons(const TaskView& task) const {
	const AssignableTask assignable{task.task_id, task.stage, task.project, task.provider, task.data_class, task.untrusted_input, task.approval.has_value()};
	std::vector<PendingReason> out;
	for (const auto& runner : runners()) {
		if (std::find(task.declined_by.begin(), task.declined_by.end(), runner.runner_id) != task.declined_by.end()) {
			out.push_back({runner.runner_id, "declined"});
			continue;
		}
		const RunnerCapability cap{runner.runner_id, runner.kind, runner.connected, runner.active, runner.capacity, runner.providers,
			runner.projects, runner.contracts, runner.data_class_max};
		const auto reason = runner_ineligibility(assignable, cap);
		out.push_back({runner.runner_id, reason ? std::string(name_of(*reason)) : std::string("eligible")});
	}
	return out;
}

void TaskLedger::handle_frame(const std::string& runner_id, const Frame& frame) {
	locked([&] {
		if (const auto* f = std::get_if<TaskClaimFrame>(&frame)) on_claim(runner_id, *f);
		else if (const auto* f = std::get_if<TaskHeartbeatFrame>(&frame)) on_heartbeat(runner_id, *f);
		else if (const auto* f = std::get_if<TaskVerdictFrame>(&frame)) on_verdict(runner_id, *f);
		else if (const auto* f = std::get_if<TaskResultFrame>(&frame)) on_result(runner_id, *f);
		return true;
	});
}

void TaskLedger::detach(const std::string& runner_id) {
	std::lock_guard lock(mutex_);
	if (const auto it = runners_.find(runner_id); it != runners_.end()) it->second.connected = false;
}

void TaskLedger::tick() {
	locked([&] {
		const auto at = deps_.now();
		std::vector<TaskRow*> expired;
		for (auto& [id, row] : tasks_) {
			auto next = expire_lease(row.record, at);
			if (next == row.record) continue;
			row.record = std::move(next);
			expired.push_back(&row);
		}
		//残せなくても人へ返す。DB では貸し出したままで、次の起動でまた期限が切れる
		if (!expired.empty()) keep(expired);
		prune(at);
		dispatch();
		return true;
	});
}

} // namespace concordia::federation
