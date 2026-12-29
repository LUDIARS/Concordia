// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 5. 口と画面
#include "loops/view.hpp"

#include "loops/definitions.hpp"

#include <algorithm>

namespace concordia::loops {

namespace {

constexpr std::size_t kLaps = 12;	//見せる前の周の数
constexpr std::size_t kHistory = 100;	//見せる移りの数

Json optional_number(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }
Json text(std::string_view value) { return Json(std::string(value)); }

std::string code_text(const Step& step) {
	if (!step.source.empty()) return std::string(step.source);
	std::string out;
	for (const auto& code : step.codes) out += (out.empty() ? "" : " / ") + code;
	return out;
}

//段の並びと説明。データは入れない
Json workflow_json(const Workflow& workflow) {
	Json steps = Json::array();
	for (const auto& step : workflow.steps) steps.push_back(Json{{"label", text(step.label)}, {"code", code_text(step)}, {"next", text(step.next)}});
	Json out{{"id", text(workflow.id)}, {"title", text(workflow.title)}, {"steps", std::move(steps)}};
	if (workflow.person) out["person"] = *workflow.person;
	if (!workflow.loops) return out;
	out["ordered"] = workflow.ordered;
	out["lapUnit"] = text(workflow.lap_unit);
	out["lapAbout"] = text(workflow.lap_about);
	out["back"] = text(workflow.back);
	out["source"] = text(workflow.source);
	if (!workflow.link.empty()) out["link"] = Json{{"href", text(workflow.link)}, {"label", text(workflow.link_label)}, {"item", text(workflow.item_link)}};
	if (!workflow.warning.empty()) out["warning"] = text(workflow.warning);
	if (workflow.detour) out["detour"] = Json{{"from", workflow.detour->from}, {"to", workflow.detour->to}, {"label", text(workflow.detour->label)}};
	return out;
}

Json item_json(const Workflow& workflow, const Tracked& row) {
	const auto position = workflow.position(row.item.code);
	return {{"key", row.item.key}, {"project", row.item.project}, {"label", row.item.label}, {"step", position ? Json(*position) : Json(nullptr)}, {"code", row.item.code},
		{"condition", text(name_of(row.item.condition))}, {"who", row.item.who}, {"what", row.item.what}, {"lap", row.lap}, {"lapCountedHere", row.lap_counted_here},
		{"enteredAt", optional_number(row.entered_at)}, {"enteredExactly", row.entered_exactly}, {"dueAt", optional_number(row.item.due_at)}};
}

//人の番の物を上に。同じ状態なら、長く待っている物から
std::vector<const Tracked*> sorted(const std::vector<Tracked>& items) {
	std::vector<const Tracked*> out;
	for (const auto& row : items) out.push_back(&row);
	std::ranges::stable_sort(out, [](const Tracked* a, const Tracked* b) {
		if (a->item.condition != b->item.condition) return a->item.condition < b->item.condition;
		return a->entered_at.value_or(0) < b->entered_at.value_or(0);
	});
	return out;
}

std::vector<std::int64_t> step_counts(const Workflow& workflow, const std::vector<Tracked>& items) {
	std::vector<std::int64_t> out(workflow.steps.size(), 0);
	for (const auto& row : items) {
		if (const auto position = workflow.position(row.item.code)) ++out[*position];
	}
	return out;
}

Json loop_json(const Workflow& workflow, const Seen& seen, const ListRequest& request) {
	auto out = workflow_json(workflow);
	out["counts"] = step_counts(workflow, seen.items);
	Json items = Json::array();
	for (const auto* row : sorted(seen.items)) {
		if (request.detail == Detail::items || (request.own && request.own(row->item))) items.push_back(item_json(workflow, *row));
	}
	out["items"] = std::move(items);
	return out;
}

Json path_json(const Workflow& workflow, const Seen& seen) {
	auto out = workflow_json(workflow);
	out["counts"] = seen.counts.steps.empty() ? std::vector<std::int64_t>(workflow.steps.size(), 0) : seen.counts.steps;
	Json asides = Json::array();
	for (const auto& aside : seen.counts.asides) asides.push_back(Json{{"label", aside.label}, {"count", aside.count}});
	out["asides"] = std::move(asides);
	return out;
}

template <class T>
std::vector<T> last_of(const std::vector<T>& rows, std::size_t count) {
	return {rows.end() - static_cast<std::ptrdiff_t>(std::min(rows.size(), count)), rows.end()};
}

} // namespace

Json list_json(const Snapshot& snapshot, const ListRequest& request) {
	Json loops = Json::array();
	Json paths = Json::array();
	for (const auto& workflow : workflows()) {
		if (request.workflow && *request.workflow != workflow.id) continue;
		const auto found = snapshot.find(workflow.id);
		const Seen seen = found == snapshot.end() ? Seen{} : found->second;
		auto row = workflow.loops ? loop_json(workflow, seen, request) : path_json(workflow, seen);
		row["used"] = seen.used;
		row["readable"] = seen.readable;
		row["readAt"] = seen.read_at > 0 ? Json(seen.read_at) : Json(nullptr);
		(workflow.loops ? loops : paths).push_back(std::move(row));
	}
	return {{"view", request.detail == Detail::items ? "items" : "counts"}, {"maySeeItems", request.may_see_items}, {"now", request.now_ms}, {"loops", std::move(loops)}, {"paths", std::move(paths)}};
}

Json run_json(const Workflow& workflow, const Tracked& row, const RunHistory& history, std::int64_t now_ms) {
	Json laps = Json::array();
	for (const auto& lap : last_of(history.laps, kLaps)) laps.push_back(Json{{"number", lap.number}, {"startedAt", lap.started_at}, {"endedAt", lap.ended_at}});
	Json steps = Json::array();
	for (const auto& step : last_of(history.steps, kHistory)) {
		const auto position = workflow.position(step.step);
		steps.push_back(Json{{"at", step.at}, {"lap", step.lap}, {"code", step.step}, {"step", position ? Json(*position) : Json(nullptr)}, {"reason", step.reason}});
	}
	return {{"now", now_ms}, {"workflow", workflow_json(workflow)}, {"item", item_json(workflow, row)}, {"laps", std::move(laps)}, {"steps", std::move(steps)},
		{"recordedFrom", history.steps.empty() ? Json(nullptr) : Json(history.steps.front().at)}};
}

const Tracked* find_run(const Snapshot& snapshot, std::string_view workflow, std::string_view key) {
	const auto seen = snapshot.find(workflow);
	if (seen == snapshot.end()) return nullptr;
	const auto found = std::ranges::find_if(seen->second.items, [&](const Tracked& row) { return row.item.key == key; });
	return found == seen->second.items.end() ? nullptr : &*found;
}

} // namespace concordia::loops
