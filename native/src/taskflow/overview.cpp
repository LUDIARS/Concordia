// Domain: taskflow
// Cc のタスクの一覧の芯 (TS 版 overview.ts・actio-overview-cache.ts・actio-store.ts の一覧の部分の写し)。説明は overview.hpp。
#include "taskflow/overview.hpp"

#include "actio/failure.hpp"
#include "actio/task_client.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <chrono>
#include <set>

namespace concordia::taskflow {

using lapilli::Json;

namespace {

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

const std::set<std::string>& retain_on_failure() {
	static const std::set<std::string> codes{"actio_read_timeout", "actio_unreachable", "actio_unavailable", "actio_response_invalid",
		"actio_service_lookup_failed", "actio_outcome_unknown"};
	return codes;
}

int status_order(const std::string& status) {
	if (status == "delegated") return 0;
	if (status == "pending") return 1;
	if (status == "done") return 2;
	return 3;
}

} // namespace

OverviewDocument overview_document(const actio::Binding& binding, const Json& task) {
	const auto sessions = actio::task_session_metadata(task.at("pluginPayload"));
	OverviewDocument out;
	const auto id = task.at("id").get<std::string>();
	out.path = "actio:" + id;
	out.repo_path = binding.repo_path;
	out.title = task.at("title").get<std::string>();
	out.task = id;
	out.project = binding.project;
	const auto& payload = task.at("pluginPayload");
	const auto kind = payload.is_object() ? payload.find("kind") : payload.end();
	out.kind = payload.is_object() && kind != payload.end() && kind->is_string() ? kind->get<std::string>() : std::string("実装");
	out.status = actio::workflow_status(task.at("status").get<std::string>());
	out.created = lapilli::text::js_slice(task.at("createdAt").get<std::string>(), 0, 10);
	out.issued_by_session_id = sessions.issued_by_session_id;
	out.working_session_id = sessions.working_session_id;
	out.subsidiary_id = binding.subsidiary_id;
	return out;
}

OverviewScan load_overview(const std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>& bindings,
	const std::function<actio::OverviewPages(const actio::Binding&)>& list, const std::optional<std::string>& project) {
	const auto selection = project ? std::optional<actio::BindingScope>(actio::BindingScope::project(*project)) : std::nullopt;
	OverviewScan out;
	for (const auto& binding : bindings(selection)) {
		//古い読み手が絞り込みを無視しても、関係の無いタスクは読まない
		if (!actio::matches_scope(binding.project, binding.repo_path, selection)) continue;
		const auto pages = list(binding);
		for (const auto& task : pages.tasks) out.documents.push_back(overview_document(binding, task));
		if (pages.partial_reason) {
			out.partial_reason = pages.partial_reason;
			return out;
		}
	}
	return out;
}

OverviewCache::OverviewCache(std::function<std::int64_t()> now, std::function<void(const std::string&)> warn)
	: now_(std::move(now)), warn_(std::move(warn)) {}

OverviewCache::~OverviewCache() { stop(); }

void OverviewCache::stop() {
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	changed_.notify_all();
	if (thread_.joinable()) thread_.join();
}

OverviewCache::EntryPtr OverviewCache::entry_locked(const std::optional<std::string>& scope) {
	for (auto it = entries_.begin(); it != entries_.end(); ++it) {
		if (it->first == scope) {
			auto entry = it->second;
			entries_.splice(entries_.end(), entries_, it);
			return entry;
		}
	}
	if (scope) {
		const auto projects = std::count_if(entries_.begin(), entries_.end(), [](const auto& item) { return item.first.has_value(); });
		if (static_cast<std::size_t>(projects) >= kOverviewProjectLimit) {
			for (auto it = entries_.begin(); it != entries_.end(); ++it) {
				if (!it->first) continue;
				//待っている読み直しは捨ててよい。読み直し中のものは終わってから次へ進む
				const auto evicted = it->second;
				std::erase_if(queue_, [&](const auto& queued) { return queued.first == evicted; });
				entries_.erase(it);
				break;
			}
		}
	}
	auto entry = std::make_shared<Entry>();
	entries_.emplace_back(scope, entry);
	return entry;
}

OverviewView OverviewCache::read(const std::optional<std::string>& scope, Load load) {
	std::unique_lock lock(mutex_);
	const auto entry = entry_locked(scope);
	if (!entry->refreshing && now_() >= entry->next_read_at && !stopping_) {
		entry->refreshing = true;
		queue_.emplace_back(entry, std::move(load));
		if (!thread_.joinable()) thread_ = std::thread([this] { worker(); });
		changed_.notify_all();
	}
	if (!entry->snapshot && !entry->error && entry->refreshing) {
		changed_.wait_for(lock, std::chrono::milliseconds(kOverviewColdWaitMs), [&] { return !entry->refreshing || stopping_; });
	}
	return view_locked(*entry);
}

void OverviewCache::worker() {
	std::unique_lock lock(mutex_);
	while (true) {
		changed_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
		if (stopping_) {
			for (auto& [entry, load] : queue_) entry->refreshing = false;
			queue_.clear();
			changed_.notify_all();
			return;
		}
		auto [entry, load] = std::move(queue_.front());
		queue_.pop_front();
		lock.unlock();
		refresh(entry, load);
		lock.lock();
		entry->refreshing = false;
		changed_.notify_all();
	}
}

void OverviewCache::refresh(const EntryPtr& entry, const Load& load) {
	try {
		auto scan = load();
		const std::lock_guard lock(mutex_);
		Snapshot candidate{std::move(scan), now_(), true};
		candidate.complete = !candidate.scan.partial_reason;
		const auto error = candidate.scan.partial_reason;
		const auto next = candidate.fetched_at + (candidate.complete ? kOverviewFreshMs : kOverviewRetryMs);
		//前の完全な写しを、途中までの写しで置き換えない (TS 版 selectActioOverviewSnapshot)
		if (!(entry->snapshot && entry->snapshot->complete && !candidate.complete)) entry->snapshot = std::move(candidate);
		entry->error = error;
		entry->next_read_at = next;
	} catch (const std::exception& error) {
		const auto failure = actio::describe_failure(error.what());
		if (warn_) warn_("Actio overview refresh failed: reason=" + failure.code);
		const std::lock_guard lock(mutex_);
		if (!retain_on_failure().contains(failure.code)) entry->snapshot.reset();
		entry->error = failure.code;
		entry->next_read_at = now_() + kOverviewRetryMs;
	}
}

OverviewView OverviewCache::view_locked(const Entry& entry) const {
	OverviewView out;
	if (entry.snapshot) {
		out.documents = entry.snapshot->scan.documents;
		out.partial_reason = entry.snapshot->scan.partial_reason;
		out.freshness.fetched_at = shared::format_iso_ms(entry.snapshot->fetched_at);
	}
	out.freshness.refreshing = entry.refreshing;
	out.freshness.stale = entry.snapshot
		&& (!entry.snapshot->complete || entry.error.has_value() || now_() - entry.snapshot->fetched_at >= kOverviewFreshMs);
	out.freshness.refresh_error = entry.error;
	return out;
}

std::optional<std::string> normalize_subsidiary_id(std::string_view value) {
	auto normalized = lapilli::text::js_trim(value);
	if (normalized.empty() || lapilli::text::js_length(normalized) > 120) return std::nullopt;
	return normalized;
}

OverviewQueryResult parse_overview_query(std::string_view raw_query) {
	const auto params = lapilli::url::parse_query(raw_query);
	const auto get = [&](const char* name) { return lapilli::url::query_get(params, name); };
	OverviewQuery query;
	if (const auto project = get("project")) {
		auto value = lapilli::text::ascii_lower(lapilli::text::js_trim(*project));
		if (!value.empty()) query.project = std::move(value);
	}
	if (const auto status = get("status")) {
		auto value = lapilli::text::js_trim(*status);
		if (!value.empty()) {
			if (value != "pending" && value != "delegated" && value != "done" && value != "cancelled") return {std::nullopt, "invalid_status"};
			query.status = std::move(value);
		}
	}
	if (const auto team = get("team_id")) {
		auto value = lapilli::text::js_trim(*team);
		if (!value.empty()) query.team_id = std::move(value);
	}
	const auto subsidiary_raw = get("subsidiary_id");
	const auto head_office = get("head_office");
	std::optional<std::string> subsidiary;
	if (subsidiary_raw) {
		subsidiary = normalize_subsidiary_id(*subsidiary_raw);
		if (!subsidiary) return {std::nullopt, "invalid_subsidiary_id"};
	}
	if (head_office && *head_office != "1") return {std::nullopt, "invalid_head_office"};
	if (subsidiary && head_office) return {std::nullopt, "conflicting_organization_scope"};
	if (subsidiary) {
		query.scope = OverviewQuery::Scope::subsidiary;
		query.subsidiary_id = *subsidiary;
	} else if (head_office) {
		query.scope = OverviewQuery::Scope::head_office;
	}
	return {query, ""};
}

Json read_overview(OverviewCache& cache, const std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>& bindings,
	const std::function<actio::OverviewPages(const actio::Binding&)>& list, const OverviewQuery& query, std::int64_t generated_at_seconds) {
	const auto project = query.project;
	const auto view = cache.read(project, [bindings, list, project] { return load_overview(bindings, list, project); });
	return overview_response(view, query, generated_at_seconds);
}

Json overview_response(const OverviewView& view, const OverviewQuery& query, std::int64_t generated_at_seconds) {
	std::vector<const OverviewDocument*> rows;
	for (const auto& document : view.documents) rows.push_back(&document);
	//TS 版 compareRows (ci_status はどれも unknown なので並べに効かない)
	std::stable_sort(rows.begin(), rows.end(), [](const OverviewDocument* a, const OverviewDocument* b) {
		if (const int by_status = status_order(a->status) - status_order(b->status)) return by_status < 0;
		if (const int by_project = locale_compare(a->project, b->project)) return by_project < 0;
		return locale_compare(a->title, b->title) < 0;
	});
	Json tasks = Json::array();
	Json counts = Json::object();
	std::int64_t total = 0, pending = 0, delegated = 0, done = 0, cancelled = 0;
	for (const auto* row : rows) {
		if (query.project && lapilli::text::ascii_lower(row->project) != *query.project) continue;
		if (query.team_id) continue;	//チーム (run・セッションから引く) は C++ 版ではいつも null
		if (query.scope == OverviewQuery::Scope::head_office && row->subsidiary_id && !row->subsidiary_id->empty()) continue;
		if (query.scope == OverviewQuery::Scope::subsidiary && row->subsidiary_id != query.subsidiary_id) continue;
		if (query.status && row->status != *query.status) continue;
		++total;
		pending += row->status == "pending";
		delegated += row->status == "delegated";
		done += row->status == "done";
		cancelled += row->status == "cancelled";
		Json execution = Json::object();
		execution["state"] = "not_started";
		execution["received_at"] = nullptr;
		execution["current_action"] = nullptr;
		execution["last_response"] = nullptr;
		execution["stop_reason"] = nullptr;
		execution["artifacts"] = Json::array();
		Json task = Json::object();
		task["path"] = row->path;
		task["repo_path"] = row->repo_path;
		task["title"] = row->title;
		task["task"] = row->task;
		task["project"] = row->project;
		task["kind"] = row->kind;
		task["status"] = row->status;
		task["created"] = row->created;
		task["assignee"] = nullptr;
		task["source_session"] = nullptr;
		task["issued_by_session_id"] = nullable(row->issued_by_session_id);
		task["working_session_id"] = nullable(row->working_session_id);
		task["session_status"] = nullptr;
		task["parent_session_id"] = nullptr;
		task["child_session_id"] = nullptr;
		task["delegation_run_id"] = nullptr;
		task["delegation_status"] = nullptr;
		task["team_id"] = nullptr;
		task["subsidiary_id"] = nullable(row->subsidiary_id);
		task["pr"] = nullptr;
		task["ci_status"] = "unknown";
		task["execution"] = std::move(execution);
		tasks.push_back(std::move(task));
	}
	counts["total"] = total;
	counts["pending"] = pending;
	counts["delegated"] = delegated;
	counts["done"] = done;
	counts["cancelled"] = cancelled;
	counts["ci_failure"] = 0;
	counts["ci_pending"] = 0;
	Json out = Json::object();
	out["generated_at"] = generated_at_seconds;
	out["counts"] = std::move(counts);
	out["tasks"] = std::move(tasks);
	if (view.partial_reason) out["partial_reason"] = *view.partial_reason;
	out["fetched_at"] = nullable(view.freshness.fetched_at);
	out["refreshing"] = view.freshness.refreshing;
	out["stale"] = view.freshness.stale;
	out["refresh_error"] = nullable(view.freshness.refresh_error);
	return out;
}

} // namespace concordia::taskflow
