// Domain: gen5-flow
#include "gen5/job_store.hpp"

#include <algorithm>

namespace concordia::gen5 {

using lapilli::sqlite::Statement;

namespace {

constexpr const char* kCreate = R"SQL(
CREATE TABLE gen5_jobs (
  key TEXT PRIMARY KEY,
  kind TEXT NOT NULL CHECK (kind IN ('proposal', 'adoption', 'implement', 'replay')),
  project_code TEXT NOT NULL,
  origin_key TEXT NOT NULL,
  state TEXT NOT NULL CHECK (state IN ('pending', 'running', 'done', 'failed')),
  attempts INTEGER NOT NULL DEFAULT 0,
  next_attempt_at INTEGER NOT NULL,
  payload TEXT,
  last_error TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
);
CREATE INDEX gen5_jobs_due ON gen5_jobs (state, kind, next_attempt_at);
)SQL";

const std::vector<std::string> kColumns = {
	"key", "kind", "project_code", "origin_key", "state", "attempts", "next_attempt_at", "payload", "last_error", "created_at", "updated_at",
};

constexpr const char* kSelect = "SELECT key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error FROM gen5_jobs ";

JobState parse_state(const std::string& name) {
	if (name == "running") return JobState::Running;
	if (name == "done") return JobState::Done;
	if (name == "failed") return JobState::Failed;
	return JobState::Pending;
}

Job read_job(const Statement& s) {
	Job job;
	job.key = s.column_text(0);
	job.kind = parse_job_kind(s.column_text(1)).value_or(JobKind::Proposal);
	job.project_code = s.column_text(2);
	job.origin_key = s.column_text(3);
	job.state = parse_state(s.column_text(4));
	job.attempts = static_cast<int>(s.column_int64(5));
	job.next_attempt_at = s.column_int64(6);
	job.payload = s.column_optional<std::string>(7);
	job.last_error = s.column_optional<std::string>(8);
	return job;
}

std::string placeholders(std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += i == 0 ? "?" : ",?";
	return out;
}

} // namespace

const char* job_kind_name(JobKind kind) {
	switch (kind) {
	case JobKind::Proposal: return "proposal";
	case JobKind::Adoption: return "adoption";
	case JobKind::Implement: return "implement";
	case JobKind::Replay: return "replay";
	}
	return "proposal";
}

std::optional<JobKind> parse_job_kind(std::string_view name) {
	for (auto kind : {JobKind::Proposal, JobKind::Adoption, JobKind::Implement, JobKind::Replay}) {
		if (name == job_kind_name(kind)) return kind;
	}
	return std::nullopt;
}

const char* job_state_name(JobState state) {
	switch (state) {
	case JobState::Pending: return "pending";
	case JobState::Running: return "running";
	case JobState::Done: return "done";
	case JobState::Failed: return "failed";
	}
	return "pending";
}

SqliteJobStore::SqliteJobStore(lapilli::sqlite::Database db) : db_(std::move(db)) {
	lapilli::sqlite::Transaction tx(db_);
	auto columns = db_.table_columns("gen5_jobs");
	if (columns.empty()) {
		db_.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kColumns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw JobStoreSchemaError("gen5_jobs lacks columns: " + missing);
		//migration 185 のままだと kind に implement を入れられない
		auto sql = db_.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'gen5_jobs'");
		const auto ddl = sql.first([](const Statement& s) { return s.column_text(0); }).value_or("");
		if (ddl.find("'implement'") == std::string::npos) {
			throw JobStoreSchemaError("gen5_jobs.kind does not allow implement (apply the TS migration 186 first)");
		}
	}
	tx.commit();
}

bool SqliteJobStore::enqueue(const NewJob& job, std::int64_t now) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO gen5_jobs (key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, "
		"last_error, created_at, updated_at) VALUES (?, ?, ?, ?, 'pending', 0, ?, ?, NULL, ?, ?) ON CONFLICT(key) DO NOTHING");
	stmt.bind_all(job.key, std::string(job_kind_name(job.kind)), job.project_code, job.origin_key, now, job.payload, now, now);
	return stmt.run().changes == 1;
}

std::vector<Job> SqliteJobStore::due(const std::vector<JobKind>& kinds, std::int64_t now, int limit) {
	if (kinds.empty()) return {};
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string(kSelect) + "WHERE state = 'pending' AND kind IN (" + placeholders(kinds.size()) +
		") AND next_attempt_at <= ? ORDER BY next_attempt_at, created_at LIMIT ?");
	int index = 1;
	for (auto kind : kinds) stmt.bind(index++, std::string(job_kind_name(kind)));
	stmt.bind(index++, now);
	stmt.bind(index, static_cast<std::int64_t>(limit));
	std::vector<Job> out;
	stmt.for_each([&out](const Statement& s) { out.push_back(read_job(s)); });
	return out;
}

bool SqliteJobStore::claim(const std::string& key, std::int64_t now) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE gen5_jobs SET state = 'running', updated_at = ? WHERE key = ? AND state = 'pending'");
	stmt.bind_all(now, key);
	return stmt.run().changes == 1;
}

void SqliteJobStore::finish(const std::string& key, JobState state, std::int64_t now, const PayloadPatch& payload,
	const std::optional<std::string>& last_error) {
	std::lock_guard lock(mutex_);
	const auto current = find_locked(key);
	const std::optional<std::string> value = payload.set ? payload.value : (current ? current->payload : std::nullopt);
	auto stmt = db_.prepare("UPDATE gen5_jobs SET state = ?, payload = ?, last_error = ?, updated_at = ? WHERE key = ?");
	stmt.bind_all(std::string(job_state_name(state)), value, last_error, now, key);
	stmt.run();
}

void SqliteJobStore::retry(const std::string& key, std::int64_t next_attempt_at, std::int64_t now, int attempts,
	const PayloadPatch& payload, const std::optional<std::string>& last_error) {
	std::lock_guard lock(mutex_);
	const auto current = find_locked(key);
	const std::optional<std::string> value = payload.set ? payload.value : (current ? current->payload : std::nullopt);
	auto stmt = db_.prepare("UPDATE gen5_jobs SET state = 'pending', attempts = ?, next_attempt_at = ?, payload = ?, last_error = ?, "
		"updated_at = ? WHERE key = ?");
	stmt.bind_all(static_cast<std::int64_t>(attempts), next_attempt_at, value, last_error, now, key);
	stmt.run();
}

int SqliteJobStore::recover_running(std::int64_t now) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE gen5_jobs SET state = 'pending', attempts = attempts + 1, next_attempt_at = ?, "
		"last_error = 'Cc stopped while the job was running', updated_at = ? WHERE state = 'running'");
	stmt.bind_all(now, now);
	return static_cast<int>(stmt.run().changes);
}

std::optional<Job> SqliteJobStore::find(const std::string& key) {
	std::lock_guard lock(mutex_);
	return find_locked(key);
}

std::optional<Job> SqliteJobStore::find_locked(const std::string& key) {
	auto stmt = db_.prepare(std::string(kSelect) + "WHERE key = ?");
	stmt.bind_all(key);
	return stmt.first(read_job);
}

} // namespace concordia::gen5
