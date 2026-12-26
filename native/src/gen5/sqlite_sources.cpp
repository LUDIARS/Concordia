// Domain: gen5-flow
#include "gen5/sqlite_sources.hpp"

namespace concordia::gen5 {

using lapilli::sqlite::Statement;

namespace {

//"?,?,?" (値は埋め込まない。数だけ)
std::string placeholders(std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += i == 0 ? "?" : ",?";
	return out;
}

MergeReturnFact read_fact(const Statement& s) {
	MergeReturnFact fact;
	fact.status = s.column_text(0);
	fact.merge_commit_sha = s.column_text(1);
	fact.branch = s.column_text(2);
	fact.reason = s.column_optional<std::string>(3);
	fact.observed_at = s.column_int64(4);
	return fact;
}

} // namespace

SqliteGen5Store::SqliteGen5Store(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::vector<ProjectCodeCandidate> SqliteGen5Store::list() const {
	std::lock_guard lock(mutex_);
	if (db_.table_columns("project_codes").empty()) return {};
	auto stmt = db_.prepare("SELECT code, project FROM project_codes ORDER BY code");
	std::vector<ProjectCodeCandidate> rows;
	stmt.for_each([&rows](const Statement& s) { rows.push_back({s.column_text(0), s.column_text(1)}); });
	return rows;
}

std::vector<std::string> SqliteGen5Store::event_project_codes() const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT DISTINCT project_code FROM management_events ORDER BY project_code");
	std::vector<std::string> codes;
	stmt.for_each([&codes](const Statement& s) { codes.push_back(s.column_text(0)); });
	return codes;
}

std::vector<Signal> SqliteGen5Store::latest_events_by_source_kind(const std::vector<std::string>& projects) const {
	if (projects.empty()) return {};
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT e.seq, e.source, e.kind, e.summary, e.observed_at, e.created_at FROM management_events e JOIN ("
		"SELECT MAX(seq) AS seq FROM management_events WHERE project_code IN (" + placeholders(projects.size()) + ") "
		"GROUP BY source, kind) latest ON e.seq = latest.seq ORDER BY e.seq");
	for (std::size_t i = 0; i < projects.size(); ++i) stmt.bind(static_cast<int>(i + 1), projects[i]);
	std::vector<Signal> out;
	stmt.for_each([&out](const Statement& s) {
		out.push_back(Signal{s.column_int64(0), s.column_text(1), s.column_text(2), s.column_text(3), s.column_int64(4), s.column_int64(5)});
	});
	return out;
}

std::optional<MergeReturnFact> SqliteGen5Store::latest_merge_return(const std::string& project_code, bool queued_only) const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(queued_only
		? "SELECT status, merge_commit_sha, branch, reason, observed_at FROM merge_playtest_returns "
		  "WHERE project_code = ? AND status = 'queued' ORDER BY id DESC LIMIT 1"
		: "SELECT status, merge_commit_sha, branch, reason, observed_at FROM merge_playtest_returns "
		  "WHERE project_code = ? ORDER BY id DESC LIMIT 1");
	stmt.bind_all(project_code);
	return stmt.first(read_fact);
}

std::vector<Signal> SqliteGen5Store::signals(const std::string& project_code, const std::vector<ProjectCodeCandidate>& registered) const {
	const auto aliases = event_project_aliases(project_code, event_project_codes(), registered);
	std::vector<Signal> out = latest_events_by_source_kind(aliases);
	const auto merged = merge_return_signals(latest_merge_return(project_code, false), latest_merge_return(project_code, true));
	out.insert(out.end(), merged.begin(), merged.end());
	return out;
}

} // namespace concordia::gen5
