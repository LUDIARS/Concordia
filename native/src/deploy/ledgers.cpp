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

//C++ 版で足した表
constexpr const char* kCreatePending = R"SQL(CREATE TABLE IF NOT EXISTS notice_pending (
      kind TEXT NOT NULL,
      subject TEXT NOT NULL,
      version TEXT NOT NULL,
      target TEXT NOT NULL,
      queued_at INTEGER NOT NULL,
      PRIMARY KEY (kind, subject, version, target)
    ))SQL";
constexpr const char* kCreateInbox = R"SQL(CREATE TABLE IF NOT EXISTS notice_inbox (
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      kind TEXT NOT NULL,
      body TEXT NOT NULL,
      received_at INTEGER NOT NULL,
      retries INTEGER NOT NULL DEFAULT 0
    ))SQL";
constexpr const char* kCreateServiceNotice = R"SQL(CREATE TABLE IF NOT EXISTS service_notice_ledger (
      sender TEXT NOT NULL,
      notice_id TEXT NOT NULL,
      received_at INTEGER NOT NULL,
      PRIMARY KEY (sender, notice_id)
    ))SQL";
constexpr const char* kCreateCheckoutQueue = R"SQL(CREATE TABLE IF NOT EXISTS checkout_deploy_queue (
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      repository TEXT NOT NULL,
      sha TEXT,
      queued_at INTEGER NOT NULL,
      started_at INTEGER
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
		{"notice_pending", kCreatePending, {"kind", "subject", "version", "target", "queued_at"}},
		{"notice_inbox", kCreateInbox, {"id", "kind", "body", "received_at", "retries"}},
		{"service_notice_ledger", kCreateServiceNotice, {"sender", "notice_id", "received_at"}},
		{"checkout_deploy_queue", kCreateCheckoutQueue, {"id", "repository", "sha", "queued_at", "started_at"}},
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
	return claim_deployment_locked(code, current_hash);
}

bool DeployLedgers::claim_deployment_locked(const std::string& code, const std::string& current_hash) {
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

bool DeployLedgers::claim_release_locked(const std::string& repository, const std::string& tag) {
	auto statement =
		db_.prepare("INSERT INTO release_notice_ledger(repository, tag, received_at) VALUES (?, ?, ?) ON CONFLICT(repository, tag) DO NOTHING");
	statement.bind_all(repository, tag, now_ms_());
	return statement.run().changes == 1;
}

NoticeLedger DeployLedgers::notice(const std::string& kind, const std::string& subject, const std::string& version, std::function<bool()> claim) {
	const auto turn = kind + "\n" + subject + "\n" + version;
	NoticeLedger out;
	out.begin = [this, kind, subject, version, turn, claim = std::move(claim)](const std::vector<std::string>& targets) -> std::optional<std::vector<std::string>> {
		const std::lock_guard lock(mutex_);
		if (sending_.contains(turn)) return std::nullopt;
		lapilli::sqlite::Transaction tx(db_);
		std::vector<std::string> due;
		if (claim()) {
			due = targets;
			for (const auto& target : due) {
				auto insert = db_.prepare("INSERT INTO notice_pending(kind, subject, version, target, queued_at) VALUES (?, ?, ?, ?, ?) ON CONFLICT DO NOTHING");
				insert.bind_all(kind, subject, version, target, now_ms_());
				insert.run();
			}
		} else {
			auto select = db_.prepare("SELECT target FROM notice_pending WHERE kind = ? AND subject = ? AND version = ?");
			select.bind_all(kind, subject, version);
			select.for_each([&](const lapilli::sqlite::Statement& row) {
				//設定から外れた宛先には送らない
				if (auto target = row.column_text(0); std::find(targets.begin(), targets.end(), target) != targets.end()) due.push_back(std::move(target));
			});
			if (due.empty()) return std::nullopt;
		}
		tx.commit();
		sending_.insert(turn);
		return due;
	};
	out.delivered = [this, kind, subject, version](const std::string& target) {
		const std::lock_guard lock(mutex_);
		auto remove = db_.prepare("DELETE FROM notice_pending WHERE kind = ? AND subject = ? AND version = ? AND target = ?");
		remove.bind_all(kind, subject, version, target);
		remove.run();
	};
	out.end = [this, turn] {
		const std::lock_guard lock(mutex_);
		sending_.erase(turn);
	};
	return out;
}

NoticeLedger DeployLedgers::deployment(const std::string& code, const std::string& current_hash) {
	return notice("deployment", code, current_hash, [this, code, current_hash] { return claim_deployment_locked(code, current_hash); });
}

NoticeLedger DeployLedgers::release(const std::string& repository, const std::string& tag) {
	return notice("release", repository, tag, [this, repository, tag] { return claim_release_locked(repository, tag); });
}

NoticeLedger DeployLedgers::service(const std::string& sender, const std::string& notice_id) {
	return notice("service", sender, notice_id, [this, sender, notice_id] {
		auto insert = db_.prepare("INSERT INTO service_notice_ledger(sender, notice_id, received_at) VALUES (?, ?, ?) ON CONFLICT DO NOTHING");
		insert.bind_all(sender, notice_id, now_ms_());
		return insert.run().changes == 1;
	});
}

DeployLedgers::InboxNotice DeployLedgers::keep_notice(const std::string& kind, const std::string& body) {
	const std::lock_guard lock(mutex_);
	InboxNotice out{.kind = kind, .body = body, .received_at = now_ms_()};
	auto insert = db_.prepare("INSERT INTO notice_inbox(kind, body, received_at) VALUES (?, ?, ?)");
	insert.bind_all(kind, body, out.received_at);
	out.id = insert.run().last_insert_rowid;
	return out;
}

void DeployLedgers::count_notice_retry(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto update = db_.prepare("UPDATE notice_inbox SET retries = retries + 1 WHERE id = ?");
	update.bind_all(id);
	update.run();
}

void DeployLedgers::drop_notice(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto remove = db_.prepare("DELETE FROM notice_inbox WHERE id = ?");
	remove.bind_all(id);
	remove.run();
}

std::vector<DeployLedgers::InboxNotice> DeployLedgers::kept_notices() {
	const std::lock_guard lock(mutex_);
	std::vector<InboxNotice> out;
	auto select = db_.prepare("SELECT id, kind, body, received_at, retries FROM notice_inbox ORDER BY id");
	select.for_each([&out](const lapilli::sqlite::Statement& s) {
		out.push_back({s.column_int64(0), s.column_text(1), s.column_text(2), s.column_int64(3), static_cast<int>(s.column_int64(4))});
	});
	return out;
}

void DeployLedgers::queue_checkout(const std::string& repository, const std::optional<std::string>& sha) {
	const std::lock_guard lock(mutex_);
	auto insert = db_.prepare(
		"INSERT INTO checkout_deploy_queue(repository, sha, queued_at) SELECT ?1, ?2, ?3 WHERE NOT EXISTS "
		"(SELECT 1 FROM checkout_deploy_queue WHERE repository = ?1 AND sha IS NOT NULL AND sha = ?2 AND started_at IS NULL)");
	insert.bind_all(repository, sha, now_ms_());
	insert.run();
}

namespace {

DeployLedgers::CheckoutJob read_checkout(const lapilli::sqlite::Statement& s) { return {s.column_int64(0), s.column_text(1), s.column_optional<std::string>(2)}; }

} // namespace

std::optional<DeployLedgers::CheckoutJob> DeployLedgers::start_checkout() {
	const std::lock_guard lock(mutex_);
	auto select = db_.prepare("SELECT id, repository, sha FROM checkout_deploy_queue WHERE started_at IS NULL ORDER BY id LIMIT 1");
	auto job = select.first(read_checkout);
	if (!job) return std::nullopt;
	auto update = db_.prepare("UPDATE checkout_deploy_queue SET started_at = ? WHERE id = ?");
	update.bind_all(now_ms_(), job->id);
	update.run();
	return job;
}

void DeployLedgers::finish_checkout(std::int64_t id) {
	const std::lock_guard lock(mutex_);
	auto remove = db_.prepare("DELETE FROM checkout_deploy_queue WHERE id = ?");
	remove.bind_all(id);
	remove.run();
}

std::vector<DeployLedgers::CheckoutJob> DeployLedgers::take_interrupted_checkouts() {
	const std::lock_guard lock(mutex_);
	std::vector<CheckoutJob> out;
	auto select = db_.prepare("SELECT id, repository, sha FROM checkout_deploy_queue WHERE started_at IS NOT NULL ORDER BY id");
	select.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(read_checkout(s)); });
	db_.exec("DELETE FROM checkout_deploy_queue WHERE started_at IS NOT NULL");
	return out;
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
