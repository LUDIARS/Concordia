#include "unity_hub/sprint_view.hpp"

#include "org/store.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <algorithm>
#include <array>

namespace concordia::unity_hub {

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kJstOffsetMs = 9LL * 60 * 60 * 1000;
constexpr std::array<std::string_view, 5> kStatusOrder = {"in_progress", "blocked", "open", "done", "cancelled"};

std::optional<std::int64_t> utc_midnight(const std::string& date) { return shared::parse_iso_ms(date + "T00:00:00Z"); }

//暦日の 00:00 JST
std::int64_t jst_midnight(const std::string& date) {
	const auto at = utc_midnight(date);
	if (!at) throw std::runtime_error("sprint date is not a calendar date");
	return *at - kJstOffsetMs;
}

double elapsed_ratio(const std::string& starts_on, const std::string& ends_on, const std::string& today) {
	const auto start = utc_midnight(starts_on);
	const auto end = utc_midnight(ends_on);
	const auto now = utc_midnight(today);
	if (end && now && *now >= *end) return 1;
	if (!start || !end || !now || *end <= *start) return 0;
	return std::clamp(static_cast<double>(*now - *start) / static_cast<double>(*end - *start), 0.0, 1.0);
}

std::optional<double> done_ratio(const ActiveSprint::Progress& progress) {
	const auto count = [&](const char* status) {
		const auto it = progress.by_status.find(status);
		return it == progress.by_status.end() ? 0.0 : it->second;
	};
	const auto total = progress.total - count("cancelled");
	return total > 0 ? std::optional(std::min(1.0, count("done") / total)) : std::nullopt;
}

std::size_t rank_of(const std::string& status) {
	return static_cast<std::size_t>(std::find(kStatusOrder.begin(), kStatusOrder.end(), status) - kStatusOrder.begin());
}

} // namespace

std::optional<double> completed_ratio(const ActiveSprint& sprint) {
	const auto own = done_ratio(sprint.project);
	return own ? own : done_ratio(sprint.all);
}

Json sprint_view(const std::string& project, const SprintState& state, std::vector<SprintTask> tasks,
	const std::function<std::optional<std::string>(const std::string&)>& url_of) {
	Json out{{"project", project}, {"sprint", nullptr}, {"tasks", Json::array()}, {"updatedAt", state.generated_at}};
	if (!state.sprint) return out;
	const auto& sprint = *state.sprint;
	const auto counted_at = shared::parse_iso_ms(state.generated_at);
	const auto today = (counted_at ? shared::format_iso_ms(*counted_at + kJstOffsetMs) : state.generated_at).substr(0, 10);
	const auto completed = completed_ratio(sprint);
	out["sprint"] = Json{{"name", sprint.name}, {"goal", org::or_null(sprint.goal)}, {"startAt", shared::format_iso_ms(jst_midnight(sprint.starts_on))},
		{"endAt", shared::format_iso_ms(jst_midnight(sprint.ends_on) + kDayMs)}, {"elapsedRatio", elapsed_ratio(sprint.starts_on, sprint.ends_on, today)},
		{"completedRatio", completed ? Json(*completed) : Json(nullptr)}};
	std::stable_sort(tasks.begin(), tasks.end(), [](const SprintTask& a, const SprintTask& b) {
		const auto x = rank_of(a.status);
		const auto y = rank_of(b.status);
		return x != y ? x < y : taskflow::locale_compare(a.title, b.title) < 0;
	});
	for (const auto& task : tasks) {
		out["tasks"].push_back(Json{{"id", task.id}, {"title", task.title}, {"status", task.status}, {"assignee", org::or_null(task.assignee)},
			{"due", org::or_null(task.due)}, {"url", org::or_null(url_of(task.id))}});
	}
	return out;
}

} // namespace concordia::unity_hub
