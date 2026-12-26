// Domain: auto-loop
#include "auto_loop/policy.hpp"

#include "http/taskflow_routes.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"
#include "taskflow/policy.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::auto_loop {

namespace {

constexpr double kMaxSafeInteger = 9007199254740991.0;
constexpr std::int64_t kBusinessShiftMs = (9 - 4) * 60 * 60 * 1000LL;	//日本時間の 4 時を 0 時に合わせる

int priority_rank(const std::optional<std::string>& priority) {
	if (!priority) return 3;
	if (*priority == "high" || *priority == "urgent" || *priority == "critical") return 0;
	if (*priority == "medium") return 1;
	return *priority == "low" ? 2 : 3;
}

bool is_open(const Candidate& task) { return task.status == "pending" && !taskflow::is_human_confirmation(task.title); }

struct Timed {
	Candidate task;
	std::optional<std::int64_t> created;
};

std::vector<Timed> timed(std::vector<Candidate> tasks) {
	std::vector<Timed> out;
	for (auto& task : tasks) {
		const auto created = taskflow::js_date_parse(task.created_at);
		out.push_back({std::move(task), created});
	}
	return out;
}

std::vector<Candidate> untimed(std::vector<Timed> rows) {
	std::vector<Candidate> out;
	for (auto& row : rows) out.push_back(std::move(row.task));
	return out;
}

//時刻が読めない物は最後。同じ時刻なら参照の順
bool earlier(const Timed& a, const Timed& b, bool newest_first) {
	if (a.created.has_value() != b.created.has_value()) return a.created.has_value();
	if (a.created != b.created) return newest_first ? *a.created > *b.created : *a.created < *b.created;
	return taskflow::locale_compare(a.task.reference, b.task.reference) < 0;
}

} // namespace

std::vector<std::string> category_labels(const std::optional<std::string>& category) {
	std::vector<std::string> out;
	for (const auto& part : lapilli::text::split(category.value_or(""), ',')) {
		auto label = lapilli::text::js_trim(part);
		if (!label.empty() && std::find(out.begin(), out.end(), label) == out.end()) out.push_back(std::move(label));
	}
	return out;
}

std::optional<std::string> category_label(std::string_view value) {
	auto label = lapilli::text::js_trim(value);
	if (label.empty() || label.find(',') != std::string::npos || label.find('\0') != std::string::npos) return std::nullopt;
	return label;
}

bool is_target(const std::string& project, const std::optional<std::string>& category, const Labels& projects, const Labels& categories) {
	if (projects.contains(project)) return true;
	const auto labels = category_labels(category);
	return std::any_of(labels.begin(), labels.end(), [&](const auto& label) { return categories.contains(label); });
}

std::vector<Candidate> order_candidates(const std::vector<Candidate>& candidates, const Labels& projects, const Labels& categories) {
	std::vector<Candidate> open;
	for (const auto& task : candidates) {
		if (is_open(task) && is_target(task.project, task.category, projects, categories)) open.push_back(task);
	}
	auto rows = timed(std::move(open));
	std::stable_sort(rows.begin(), rows.end(), [](const Timed& a, const Timed& b) {
		const int left = priority_rank(a.task.priority);
		const int right = priority_rank(b.task.priority);
		return left != right ? left < right : earlier(a, b, false);
	});
	return untimed(std::move(rows));
}

std::vector<Candidate> order_stampede(const std::vector<Candidate>& candidates) {
	std::vector<Candidate> open;
	for (const auto& task : candidates) {
		if (is_open(task) && !task.assigned) open.push_back(task);
	}
	auto rows = timed(std::move(open));
	std::stable_sort(rows.begin(), rows.end(), [](const Timed& a, const Timed& b) { return earlier(a, b, true); });
	return untimed(std::move(rows));
}

int loop_limit(bool stampede, int configured) { return stampede ? kStampedeLimit : configured; }

int configured_limit(const std::optional<std::string>& raw) {
	const auto number = raw ? http::js_number(*raw) : std::nullopt;
	if (!number || std::trunc(*number) != *number || *number <= 0 || *number > kMaxSafeInteger) return kDefaultLimit;
	return static_cast<int>(std::min(*number, 1000.0));
}

bool can_reserve(std::int64_t limit, std::int64_t reserved) { return reserved < limit; }

std::string task_revision(const std::string& title, const std::string& body, const std::optional<std::string>& priority) {
	using lapilli::json::Json;
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(Json::array({title, body, priority ? Json(*priority) : Json(nullptr)})));
}

std::string business_date(std::int64_t now_ms) { return shared::format_iso_ms(now_ms + kBusinessShiftMs).substr(0, 10); }

EffectiveState effective_state(const EffectiveInput& input) {
	EffectiveState out;
	if (!input.enabled) out.reasons.push_back({"auto_loop_disabled", "オートループの旗 (CONCORDIA_AUTO_LOOP) が切です。"});
	else if (!input.running) out.reasons.push_back({"scheduler_not_running", "巡回が動いていません。"});
	else if (!input.has_taker) out.reasons.push_back({"no_runner", "作業を受け取れる Nexus がいません (つながっていないか、Off です)。つながれば自動で続きます。"});
	out.running = out.reasons.empty();
	return out;
}

} // namespace concordia::auto_loop
