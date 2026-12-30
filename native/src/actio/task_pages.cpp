// Domain: taskflow
// Actio のタスク一覧のページ送り (TS 版 actio-task-pages.ts の写し)。説明は task_pages.hpp。
#include "actio/task_pages.hpp"

#include "actio/failure.hpp"

#include <algorithm>
#include <set>

namespace concordia::actio {

void query_set(lapilli::url::QueryList& query, const std::string& name, const std::string& value) {
	bool found = false;
	lapilli::url::QueryList out;
	for (auto& entry : query) {
		if (entry.first != name) out.push_back(std::move(entry));
		else if (!found) {
			out.emplace_back(name, value);
			found = true;
		}
	}
	if (!found) out.emplace_back(name, value);
	query = std::move(out);
}

std::string task_page_path(const lapilli::url::QueryList& query, const std::optional<std::string>& cursor) {
	auto params = query;
	query_set(params, "limit", std::to_string(kTaskPageLimit));
	if (cursor && !cursor->empty()) query_set(params, "cursor", *cursor);
	else std::erase_if(params, [](const auto& entry) { return entry.first == "cursor"; });
	return "/api/tasks?" + lapilli::url::serialize_query(params);
}

std::optional<std::string> next_task_cursor(const lapilli::Json& page) {
	if (!page.is_object()) return std::nullopt;
	const auto found = page.find("nextCursor");
	if (found == page.end() || !found->is_string() || found->get<std::string>().empty()) return std::nullopt;
	return found->get<std::string>();
}

void for_each_task_page(const TaskPageFetch& fetch, const lapilli::url::QueryList& query, const TaskItem& item,
	const TaskPageVisitor& visit) {
	const auto invalid = [] { return ActioError("Invalid Actio task list response"); };
	std::set<std::string> seen;
	std::optional<std::string> cursor;
	for (int count = 0; count < kMaxTaskPages; ++count) {
		const auto page = fetch(task_page_path(query, cursor));
		if (!page.is_object()) throw invalid();
		const auto tasks = page.find("tasks");
		if (tasks == page.end() || !tasks->is_array()) throw invalid();
		if (const auto next = page.find("nextCursor"); next != page.end() && !next->is_string() && !next->is_null()) throw invalid();
		std::vector<lapilli::Json> rows;
		rows.reserve(tasks->size());
		for (const auto& task : *tasks) {
			auto row = item(task);
			if (!row) throw invalid();
			rows.push_back(std::move(*row));
		}
		if (!visit(std::move(rows))) return;
		cursor = next_task_cursor(page);
		if (!cursor) return;
		if (!seen.insert(*cursor).second) throw ActioError("Actio task list cursor repeated");
	}
	throw ActioError("Actio task list exceeded the page limit");
}

std::vector<lapilli::Json> read_all_tasks(const TaskPageFetch& fetch, const lapilli::url::QueryList& query, const TaskItem& item) {
	std::vector<lapilli::Json> out;
	for_each_task_page(fetch, query, item, [&](std::vector<lapilli::Json>&& tasks) {
		for (auto& task : tasks) out.push_back(std::move(task));
		return true;
	});
	return out;
}

} // namespace concordia::actio
