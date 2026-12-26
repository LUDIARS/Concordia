// Domain: auto-loop
#include "auto_loop/status.hpp"

#include "taskflow/collation.hpp"
#include "taskflow/policy.hpp"

#include <algorithm>
#include <set>

namespace concordia::auto_loop {

namespace {

std::optional<Bucket> bucket_of(const LoopTask* row, const Candidate* task, bool waiting, bool covered) {
	const auto phase = row ? row->phase : std::string();
	const auto is = [&](std::initializer_list<const char*> names) { return std::find(names.begin(), names.end(), phase) != names.end(); };
	if (is({"reserved", "delegated", "pr_submitted", "stopping"})) return Bucket::Processing;
	if (phase == "failed") return Bucket::Failed;
	if (phase == "timed_out") return Bucket::TimedOut;
	if (is({"preflight_needed", "preconfirm", "unclear", "implemented"})) {
		if (task && (task->status == "done" || task->status == "cancelled")) return std::nullopt;
		return phase == "implemented" ? Bucket::ImplementedReview : Bucket::HumanReply;
	}
	if (is({"completed", "declined"})) return std::nullopt;
	//承認が済んで、渡すのを待っている (受け手の着手の印が付いていることがある)
	if (phase == "preflight_confirmed" && covered && task->status != "pending" && task->status != "done" && task->status != "cancelled") return Bucket::Waiting;
	return waiting ? std::optional(Bucket::Waiting) : std::nullopt;
}

Json counts_of(const std::map<std::string, Counts>& groups, const std::string& key) {
	const auto it = groups.find(key);
	return (it == groups.end() ? Counts{} : it->second).to_json();
}

} // namespace

Json Counts::to_json() const {
	const auto of = [&](Bucket bucket) {
		const auto it = values.find(bucket);
		return it == values.end() ? std::int64_t{0} : it->second;
	};
	return Json{{"waiting", of(Bucket::Waiting)}, {"processing", of(Bucket::Processing)}, {"humanReply", of(Bucket::HumanReply)}, {"implementedReview", of(Bucket::ImplementedReview)},
		{"failed", of(Bucket::Failed)}, {"timedOut", of(Bucket::TimedOut)}};
}

std::vector<CountedTask> classify(const std::vector<Candidate>& tasks, const std::vector<LoopTask>& tracked, const Store::Scope& scope) {
	std::vector<std::string> order;
	std::map<std::string, const Candidate*> actio;
	std::map<std::string, const LoopTask*> ledger;
	for (const auto& task : tasks) {
		if (actio.insert_or_assign(task.reference, &task).second) order.push_back(task.reference);
	}
	for (const auto& row : tracked) {
		if (ledger.insert_or_assign(row.reference, &row).second && !actio.contains(row.reference)) order.push_back(row.reference);
	}
	std::vector<CountedTask> out;
	for (const auto& reference : order) {
		const auto found_task = actio.find(reference);
		const auto found_row = ledger.find(reference);
		const auto* task = found_task == actio.end() ? nullptr : found_task->second;
		const auto* row = found_row == ledger.end() ? nullptr : found_row->second;
		//どちらかの一覧から来た番号なので、両方が無いことはない
		if (task == nullptr && row == nullptr) continue;
		const auto project = task ? task->project : row->project;
		if (project.empty()) continue;
		const bool waiting = task && task->status == "pending" && !task->assigned && !taskflow::is_human_confirmation(task->title) && scope.covers(task->project, task->category);
		const auto bucket = bucket_of(row, task, waiting, task && scope.covers(task->project, task->category));
		if (bucket) out.push_back({reference, project, category_labels(task ? task->category : row->category), *bucket});
	}
	return out;
}

StatusCounts count(const std::vector<CountedTask>& items) {
	//同じ作業は最後の 1 つだけ
	std::map<std::string, const CountedTask*> unique;
	for (const auto& item : items) unique[item.reference] = &item;
	StatusCounts out;
	for (const auto& [reference, item] : unique) {
		out.total.add(item->bucket);
		out.projects[item->project].add(item->bucket);
		for (const auto& label : std::set<std::string>(item->labels.begin(), item->labels.end())) out.categories[label].add(item->bucket);
	}
	return out;
}

Status::Status(Store& store, StatusPorts ports)
	: store_(store), ports_(std::move(ports)),
	  tasks_(ports_.list_tasks, ports_.post, ports_.now, [log = ports_.log](const std::string& error) { if (log) log("auto-loop: reading the tasks for the status failed: " + error); }),
	  categories_(ports_.list_categories, ports_.post, ports_.now, [log = ports_.log](const std::string& error) { if (log) log("auto-loop: reading the categories failed: " + error); }) {}

std::optional<bool> Status::has_category(const std::string& label) {
	if (store_.scope().categories.contains(label)) return true;
	const auto catalog = categories_.read();
	if (!catalog.value) return std::nullopt;
	return std::find(catalog.value->begin(), catalog.value->end(), label) != catalog.value->end();
}

Json Status::read() {
	const auto tasks = tasks_.read();
	const auto catalog = categories_.read();
	const auto scope = store_.scope();
	const auto counts = count(classify(tasks.value.value_or(std::vector<Candidate>{}), store_.tasks(), scope));
	const auto known = catalog.value.value_or(std::vector<std::string>{});
	const std::set<std::string> available(known.begin(), known.end());
	std::set<std::string> labels = available;
	labels.insert(scope.categories.begin(), scope.categories.end());
	for (const auto& [label, unused] : counts.categories) labels.insert(label);
	std::vector<std::string> sorted(labels.begin(), labels.end());
	std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return taskflow::locale_compare(a, b) < 0; });

	Json projects = Json::array();
	for (const auto& [code, project] : ports_.projects()) projects.push_back(Json{{"code", code}, {"project", project}, {"enabled", scope.projects.contains(code)}, {"counts", counts_of(counts.projects, code)}});
	Json categories = Json::array();
	for (const auto& label : sorted) {
		categories.push_back(Json{{"label", label}, {"enabled", scope.categories.contains(label)}, {"available", available.contains(label) && category_label(label) == label},
			{"counts", counts_of(counts.categories, label)}});
	}
	const auto effective = ports_.effective();
	Json reasons = Json::array();
	for (const auto& reason : effective.reasons) reasons.push_back(Json{{"code", reason.code}, {"text", reason.text}});
	return Json{{"projects", projects}, {"categories", categories}, {"stampede", scope.stampede}, {"totals", counts.total.to_json()},
		{"slots", Json{{"used", store_.slots_used()}, {"limit", loop_limit(scope.stampede, ports_.configured_limit())}}}, {"reportTime", kReportTime}, {"timeZone", "Asia/Tokyo"},
		{"tasksState", tasks.state}, {"categoriesState", catalog.state}, {"effective", Json{{"running", effective.running}, {"reasons", reasons}}}};
}

} // namespace concordia::auto_loop
