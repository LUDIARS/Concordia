// Domain: service-deployed-notify
// @spec デプロイ反映通知
// 配備とリリースの知らせの台帳 (P7g)。説明は ledgers.hpp。
#include "deploy/ledgers.hpp"

#include <algorithm>
#include <vector>

namespace concordia::deploy {

namespace {

//TS 版 src/db/schema.ts の移行 101・104・105・140 と同じ文
constexpr const char* kCreateDeployment = R"SQL(CREATE TABLE IF NOT EXISTS service_deployment_ledger (
      code TEXT NOT NULL,
      current_hash TEXT NOT NULL,
      received_at INTEGER NOT NULL,
      PRIMARY KEY (code, current_hash)
    ))SQL";
constexpr const char* kCreateRelease = R"SQL(CREATE TABLE IF NOT EXISTS release_notice_ledger (
      repository TEXT NOT NULL,
      tag TEXT NOT NULL,
      received_at INTEGER NOT NULL,
      PRIMARY KEY (repository, tag)
    ))SQL";
constexpr const char* kCreateProject = R"SQL(CREATE TABLE IF NOT EXISTS project_notice_ledger (
      repository TEXT PRIMARY KEY,
      code TEXT NOT NULL,
      project TEXT NOT NULL,
      repo_url TEXT NOT NULL,
      armed_at INTEGER NOT NULL,
      notified_at INTEGER
    ))SQL";
constexpr const char* kCreatePackage = R"SQL(CREATE TABLE IF NOT EXISTS package_update_ledger (
      run_id TEXT NOT NULL,
      message_index INTEGER NOT NULL,
      received_at INTEGER NOT NULL,
      PRIMARY KEY (run_id, message_index)
    ))SQL";

struct TableShape {
	const char* name;
	const char* create;
	std::vector<std::string> columns;
};

const std::vector<TableShape>& tables() {
	static const std::vector<TableShape> list = {
		{"service_deployment_ledger", kCreateDeployment, {"code", "current_hash", "received_at"}},
		{"release_notice_ledger", kCreateRelease, {"repository", "tag", "received_at"}},
		{"project_notice_ledger", kCreateProject, {"repository", "code", "project", "repo_url", "armed_at", "notified_at"}},
		{"package_update_ledger", kCreatePackage, {"run_id", "message_index", "received_at"}},
	};
	return list;
}

} // namespace

void ensure_deploy_ledger_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	for (const auto& table : tables()) {
		const auto columns = db.table_columns(table.name);
		if (columns.empty()) {
			db.exec(table.create);
			continue;
		}
		std::string missing;
		for (const auto& name : table.columns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw DeployLedgerSchemaError(std::string(table.name) + " lacks columns: " + missing);
	}
	tx.commit();
}

DeployLedgers::DeployLedgers(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms) : db_(std::move(db)), now_ms_(std::move(now_ms)) {}

bool DeployLedgers::claim_deployment(const std::string& code, const std::string& current_hash) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(
		"INSERT INTO service_deployment_ledger(code, current_hash, received_at) VALUES (?, ?, ?) ON CONFLICT(code, current_hash) DO NOTHING");
	statement.bind_all(code, current_hash, now_ms_());
	return statement.run().changes == 1;
}

std::optional<std::string> DeployLedgers::latest_deployment_hash(const std::string& code) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT current_hash FROM service_deployment_ledger WHERE code = ? ORDER BY received_at DESC LIMIT 1");
	statement.bind_all(code);
	return statement.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
}

bool DeployLedgers::claim_release(const std::string& repository, const std::string& tag) {
	const std::lock_guard lock(mutex_);
	auto statement =
		db_.prepare("INSERT INTO release_notice_ledger(repository, tag, received_at) VALUES (?, ?, ?) ON CONFLICT(repository, tag) DO NOTHING");
	statement.bind_all(repository, tag, now_ms_());
	return statement.run().changes == 1;
}

bool DeployLedgers::claim_package_update(const std::string& run_id, std::size_t index) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(
		"INSERT INTO package_update_ledger(run_id, message_index, received_at) VALUES (?, ?, ?) ON CONFLICT(run_id, message_index) DO NOTHING");
	statement.bind_all(run_id, static_cast<std::int64_t>(index), now_ms_());
	return statement.run().changes == 1;
}

void DeployLedgers::release_package_update(const std::string& run_id, std::size_t index) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("DELETE FROM package_update_ledger WHERE run_id = ? AND message_index = ?");
	statement.bind_all(run_id, static_cast<std::int64_t>(index));
	statement.run();
}

bool DeployLedgers::arm_project_notice(const ProjectCreatedEvent& event) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare(R"SQL(INSERT INTO project_notice_ledger(repository, code, project, repo_url, armed_at, notified_at)
       VALUES (?, ?, ?, ?, ?, NULL) ON CONFLICT(repository) DO NOTHING)SQL");
	statement.bind_all(event.repository, event.code, event.project, event.repo_url, now_ms_());
	return statement.run().changes == 1;
}

std::optional<ProjectCreatedEvent> DeployLedgers::claim_project_notice(const std::string& repository) {
	const std::lock_guard lock(mutex_);
	auto select = db_.prepare("SELECT repository, code, project, repo_url FROM project_notice_ledger WHERE repository = ? AND notified_at IS NULL");
	select.bind_all(repository);
	const auto row = select.first([](const lapilli::sqlite::Statement& s) {
		return ProjectCreatedEvent{s.column_text(0), s.column_text(1), s.column_text(2), s.column_text(3)};
	});
	if (!row) return std::nullopt;
	auto update = db_.prepare("UPDATE project_notice_ledger SET notified_at = ? WHERE repository = ? AND notified_at IS NULL");
	update.bind_all(now_ms_(), repository);
	if (update.run().changes != 1) return std::nullopt;
	return row;
}

} // namespace concordia::deploy
