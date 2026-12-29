// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 3. 移りの記録
#include "loops/transition.hpp"

#include <algorithm>

namespace concordia::loops {

namespace {

bool holds(const std::vector<std::string_view>& list, std::string_view value) { return std::ranges::find(list, value) != list.end(); }

std::int64_t lap_after(const Workflow& workflow, const Recorded& last, const Item& item) {
	if (item.lap) return *item.lap;
	return last.lap + (holds(workflow.lap_ends, last.step) && holds(workflow.lap_begins, item.code) ? 1 : 0);
}

Reason reason_for(const Workflow& workflow, const Recorded& last, const Item& item, std::int64_t lap) {
	if (lap > last.lap) return Reason::new_lap;
	const auto from = workflow.position(last.step);
	const auto to = workflow.position(item.code);
	if (!from || !to || *from == *to) return Reason::changed;
	return *to > *from ? Reason::advanced : Reason::went_back;
}

} // namespace

std::string_view name_of(Reason value) {
	switch (value) {
	case Reason::first_seen: return "first_seen";
	case Reason::advanced: return "advanced";
	case Reason::went_back: return "went_back";
	case Reason::new_lap: return "new_lap";
	case Reason::changed: break;
	}
	return "changed";
}

std::optional<Recorded> next_record(const Workflow& workflow, const std::optional<Recorded>& last, const Item& item, std::int64_t now_ms) {
	//元の台帳の時刻が先の日付でも、記録は今より後にしない
	const auto entered = std::min(item.since.value_or(item.changed_at.value_or(now_ms)), now_ms);
	if (!last) {
		if (item.ended) return std::nullopt;
		return Recorded{1, item.lap.value_or(1), item.code, std::string(name_of(Reason::first_seen)), entered};
	}
	const auto lap = lap_after(workflow, *last, item);
	if (last->step == item.code && last->lap == lap) return std::nullopt;
	return Recorded{last->turn + 1, lap, item.code, std::string(name_of(reason_for(workflow, *last, item, lap))), std::max(entered, last->at)};
}

std::vector<PastLap> past_laps(const std::vector<Recorded>& rows) {
	std::vector<PastLap> out;
	for (const auto& row : rows) {
		if (!out.empty() && out.back().number == row.lap) continue;
		if (!out.empty()) out.back().ended_at = row.at;
		out.push_back({row.lap, row.at, row.at});
	}
	if (!out.empty()) out.pop_back();	//最後は今の周
	return out;
}

} // namespace concordia::loops
