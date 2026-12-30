// Domain: workflow-loops
// @spec ワークフローのループの見える化 / 4. 読み手
#include "loops/watcher.hpp"

#include <exception>
#include <utility>

namespace concordia::loops {

Watcher::Watcher(StepStore& steps, std::function<std::int64_t()> now_ms, std::function<void(const std::string&)> log)
	: steps_(steps), now_ms_(std::move(now_ms)), log_(std::move(log)) {}

std::vector<Tracked> Watcher::track(const Workflow& workflow, std::vector<Item> items, std::int64_t now_ms) {
	const auto latest = steps_.record(workflow, items, now_ms);
	std::vector<Tracked> out;
	for (auto& item : items) {
		if (item.ended) continue;
		Tracked row;
		const auto found = latest.find(item.key);
		const auto* last = found == latest.end() ? nullptr : &found->second;
		row.lap_counted_here = !item.lap && !workflow.lap_ends.empty();
		row.lap = item.lap ? *item.lap : last != nullptr ? last->lap : 1;
		if (item.since) {
			row.entered_at = item.since;
			row.entered_exactly = true;
		} else if (last != nullptr && last->step == item.code) {
			row.entered_at = last->at;
			row.entered_exactly = last->reason != name_of(Reason::first_seen);
		}
		row.item = std::move(item);
		out.push_back(std::move(row));
	}
	return out;
}

void Watcher::put(const Workflow& workflow, Seen seen) {
	const std::lock_guard lock(mutex_);
	seen_.insert_or_assign(std::string(workflow.id), std::move(seen));
}

void Watcher::unreadable(const Workflow& workflow, const std::string& reason) {
	bool first = false;
	{
		const std::lock_guard lock(mutex_);
		auto& seen = seen_[std::string(workflow.id)];
		first = seen.readable;
		seen.used = true;
		seen.readable = false;
		for (auto& row : seen.items) {
			row.item.condition = Condition::unknown;
			row.item.who = "分かりません";
			row.item.what = "元のデータを読めません。見えているのは、最後に読めた段です。";
		}
	}
	//読めない間、同じ記録を繰り返さない
	if (first) log_("loops: " + std::string(workflow.id) + " を読めません: " + reason);
}

void Watcher::refresh_items(const Workflow& workflow, const ItemReader& read) {
	try {
		const auto now = now_ms_();
		auto items = read(now);
		put(workflow, {items.has_value(), true, now, items ? track(workflow, std::move(*items), now) : std::vector<Tracked>{}, {}});
	} catch (const std::exception& error) {
		unreadable(workflow, error.what());
	}
}

void Watcher::refresh_counts(const Workflow& workflow, const CountReader& read) {
	try {
		const auto now = now_ms_();
		auto counts = read(now);
		put(workflow, {counts.has_value(), true, now, {}, counts ? std::move(*counts) : Counts{}});
	} catch (const std::exception& error) {
		unreadable(workflow, error.what());
	}
}

Snapshot Watcher::snapshot() const {
	const std::lock_guard lock(mutex_);
	return seen_;
}

} // namespace concordia::loops
