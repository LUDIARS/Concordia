// Domain: gen5-flow
#include "gen5/driver_adapters.hpp"

#include "gen5/project_code.hpp"
#include "gen5/steps.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::gen5 {

using lapilli::sqlite::Statement;

std::vector<RegisteredProject> read_registered_projects(lapilli::sqlite::Database& db) {
	const auto columns = db.table_columns("project_codes");
	if (columns.empty()) return {};
	const auto has = [&columns](const char* name) { return std::find(columns.begin(), columns.end(), name) != columns.end(); };
	const std::string sql = std::string("SELECT code, project, ") + (has("repo_path") ? "repo_path" : "NULL") + ", " +
		(has("repo_origin") ? "repo_origin" : "NULL") + " FROM project_codes ORDER BY code";
	auto stmt = db.prepare(sql);
	std::vector<RegisteredProject> rows;
	stmt.for_each([&rows](const Statement& s) {
		rows.push_back({s.column_text(0), s.column_text(1), s.column_optional<std::string>(2), s.column_optional<std::string>(3)});
	});
	return rows;
}

RegisteredGen5Projects::RegisteredGen5Projects(RegisteredProjectsFn registered, ProjectsConfig config)
	: registered_(std::move(registered)), config_(std::move(config)) {}

std::optional<EnabledProject> RegisteredGen5Projects::by_code(const std::string& raw) const {
	const auto rows = registered_();
	std::vector<ProjectCodeCandidate> candidates;
	for (const auto& row : rows) candidates.push_back({row.code, row.project});
	const std::string code = resolve_project_code(raw, candidates);
	for (const auto& row : rows) {
		if (row.code == code) return enabled(row);
	}
	return std::nullopt;
}

std::optional<EnabledProject> RegisteredGen5Projects::by_repository(const std::string& repository) const {
	const std::string target = lapilli::text::ascii_lower(shared::normalize_repo_origin(repository));
	if (target.empty()) return std::nullopt;
	for (const auto& row : registered_()) {
		if (lapilli::text::ascii_lower(shared::normalize_repo_origin(row.repo_origin.value_or(""))) == target) return enabled(row);
	}
	return std::nullopt;
}

std::optional<EnabledProject> RegisteredGen5Projects::enabled(const RegisteredProject& row) const {
	const auto it = config_.find(row.code);
	if (it == config_.end()) return std::nullopt;
	return EnabledProject{row.code, row.project, row.repo_path, it->second};
}

ObservedEvent to_observed_event(const management::ManagementEvent& event) {
	return {event.event_key, event.source, event.kind, event.project_code, event.target_key, event.origin, event.summary, event.ref_url};
}

std::optional<std::string> EventLogLedger::latest_summary(const std::string& project_code, const std::string& kind) const {
	const auto event = log_.latest_of_kind(project_code, kCcSource, kind);
	if (!event) return std::nullopt;
	return event->summary;
}

bool EventLogLedger::has_event(const std::string& event_key) const { return log_.find_by_key(event_key).has_value(); }

std::optional<ObservedEvent> EventLogLedger::find_event(const std::string& event_key) const {
	const auto event = log_.find_by_key(event_key);
	if (!event) return std::nullopt;
	return to_observed_event(*event);
}

bool EventLogWriter::record(const EventInput& input) {
	management::InternalEventInput internal{input.event_key, input.kind, input.project_code, input.target_key, input.origin,
		input.summary, input.ref_url};
	return log_.record_internal(internal, now_()).has_value();
}

} // namespace concordia::gen5
