// Domain: execution-worker
#include "worker/store.hpp"

#include <lapilli/crypto.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::worker {

namespace {

//試行の番号は 1 度きりの乱数で、管制の期限は 6 時間まで。長く残すのは、人が照合するため
constexpr std::int64_t kKeepMs = std::int64_t{60} * 24 * 60 * 60 * 1000;

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS worker_self (
    id            INTEGER PRIMARY KEY CHECK (id = 1),
    worker        TEXT    NOT NULL,
    settings_hash TEXT    NOT NULL,
    applied_at    INTEGER NOT NULL
  );
CREATE TABLE IF NOT EXISTS worker_assignments (
    attempt_id    TEXT    PRIMARY KEY,
    ledger_epoch  TEXT    NOT NULL,
    site          TEXT    NOT NULL,
    service       TEXT    NOT NULL,
    operation     TEXT    NOT NULL,
    profile       TEXT    NOT NULL,
    target        TEXT    NOT NULL,
    request_hash  TEXT    NOT NULL,
    step          TEXT    NOT NULL,
    nonce_hash    TEXT,
    key_hash      TEXT,
    remote_id     TEXT,                 -- 起動口が返した受付の番号 (Nexus のセッションなど)。照合に使う
    created_at    INTEGER NOT NULL,
    updated_at    INTEGER NOT NULL
  );
CREATE TABLE IF NOT EXISTS worker_results (
    attempt_id    TEXT    PRIMARY KEY REFERENCES worker_assignments(attempt_id),
    body_hash     TEXT    NOT NULL,
    body          TEXT,                 -- null = 管制が受け取った
    refused       TEXT,                 -- 管制が受け取らなかった理由
    kept_at       INTEGER NOT NULL,
    delivered_at  INTEGER
  );
)SQL";

template <class... Args>
std::int64_t change(lapilli::sqlite::Database& db, const char* sql, const Args&... args) {
	auto statement = db.prepare(sql);
	statement.bind_all(args...);
	return statement.run().changes;
}
template <class... Args>
std::optional<std::string> text(lapilli::sqlite::Database& db, const char* sql, const Args&... args) {
	auto statement = db.prepare(sql);
	statement.bind_all(args...);
	return statement.first([](const lapilli::sqlite::Statement& row) { return row.column_text(0); });
}
std::int64_t count(lapilli::sqlite::Database& db, const char* sql) {
	auto statement = db.prepare(sql);
	return statement.first([](const lapilli::sqlite::Statement& row) { return row.column_int64(0); }).value_or(0);
}
std::string name(Step step) { return std::string(name_of(step)); }

} // namespace

std::string_view name_of(Step value) {
	switch (value) {
	case Step::Asking: return "asking";
	case Step::Granted: return "granted";
	case Step::Unsure: return "unsure";
	case Step::Refused: return "refused";
	case Step::Claiming: return "claiming";
	case Step::Claimed: return "claimed";
	case Step::Ended: return "ended";
	}
	return "unsure";
}

Store::Store(lapilli::sqlite::Database db, Now now_ms) : db_(std::move(db)), now_ms_(std::move(now_ms)) {
	db_.exec("PRAGMA foreign_keys=ON");
	//起動の前に残した意図が、停電で消えないように
	db_.exec("PRAGMA synchronous=FULL");
	lapilli::sqlite::Transaction tx(db_);
	db_.exec(kSchema);
	const auto now = now_ms_();
	change(db_, "UPDATE worker_assignments SET step=?, updated_at=? WHERE step=?", name(Step::Unsure), now, name(Step::Asking));
	change(db_, "DELETE FROM worker_results WHERE body IS NULL AND delivered_at < ?", now - kKeepMs);
	change(db_, "DELETE FROM worker_assignments WHERE updated_at < ? AND attempt_id NOT IN (SELECT attempt_id FROM worker_results)", now - kKeepMs);
	tx.commit();
}

std::unique_ptr<Store> Store::open(const std::string& path, Now now_ms) {
	auto db = lapilli::sqlite::Database::open(path, {.create = true});
	//同じ控えを 2 つのワーカーで使わせない
	db.exec("PRAGMA locking_mode=EXCLUSIVE");
	return std::make_unique<Store>(std::move(db), std::move(now_ms));
}

bool Store::adopt(const std::string& worker, const std::string& settings_hash) {
	const std::lock_guard lock(mutex_);
	const auto owner = text(db_, "SELECT worker FROM worker_self WHERE id=1");
	if (owner && *owner != worker) return false;
	change(db_, "INSERT INTO worker_self (id, worker, settings_hash, applied_at) VALUES (1,?,?,?) ON CONFLICT(id) DO UPDATE SET settings_hash=excluded.settings_hash, "
				"applied_at=CASE WHEN settings_hash=excluded.settings_hash THEN applied_at ELSE excluded.applied_at END",
		worker, settings_hash, now_ms_());
	return true;
}

bool Store::begin_launch(const Assignment& a) {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	return change(db_, "INSERT OR IGNORE INTO worker_assignments (attempt_id, ledger_epoch, site, service, operation, profile, target, request_hash, step, created_at, updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?)",
			   a.attempt_id, a.ledger_epoch, a.site, a.service, a.operation, a.profile, a.target, a.request_hash, name(Step::Asking), now, now) == 1;
}

void Store::set_step(const std::string& attempt_id, Step step) {
	const std::lock_guard lock(mutex_);
	if (change(db_, "UPDATE worker_assignments SET step=?, updated_at=? WHERE attempt_id=?", name(step), now_ms_(), attempt_id) != 1) throw std::runtime_error("worker store: the assignment is gone");
}

void Store::forget(const std::string& attempt_id) {
	const std::lock_guard lock(mutex_);
	change(db_, "DELETE FROM worker_assignments WHERE attempt_id=? AND step=?", attempt_id, name(Step::Asking));
}

void Store::received(const std::string& attempt_id, const std::string& remote_id) {
	const std::lock_guard lock(mutex_);
	change(db_, "UPDATE worker_assignments SET remote_id=?, updated_at=? WHERE attempt_id=? AND remote_id IS NULL", remote_id, now_ms_(), attempt_id);
}
std::optional<std::string> Store::remote_id(const std::string& attempt_id) {
	const std::lock_guard lock(mutex_);
	const auto found = text(db_, "SELECT COALESCE(remote_id,'') FROM worker_assignments WHERE attempt_id=?", attempt_id);
	return found && !found->empty() ? found : std::nullopt;
}

std::optional<Step> Store::step_of(const std::string& attempt_id) {
	const std::lock_guard lock(mutex_);
	const auto found = text(db_, "SELECT step FROM worker_assignments WHERE attempt_id=?", attempt_id);
	if (!found) return std::nullopt;
	for (const auto each : {Step::Asking, Step::Granted, Step::Refused, Step::Claiming, Step::Claimed, Step::Ended}) {
		if (name_of(each) == *found) return each;
	}
	return Step::Unsure;
}

bool Store::begin_claim(const std::string& attempt_id, const std::string& nonce) {
	const std::lock_guard lock(mutex_);
	const auto hash = lapilli::crypto::sha256_hex(nonce);
	//同じランナーの聞き直しには、進み具合を変えずに答える
	return change(db_, "UPDATE worker_assignments SET step=CASE WHEN step=? THEN ? ELSE step END, nonce_hash=?, updated_at=? "
					   "WHERE attempt_id=? AND ((step=? AND nonce_hash IS NULL) OR (step IN (?,?) AND nonce_hash=?))",
			   name(Step::Granted), name(Step::Claiming), hash, now_ms_(), attempt_id, name(Step::Granted), name(Step::Claiming), name(Step::Claimed), hash) == 1;
}

void Store::claimed(const std::string& attempt_id, const std::string& key) {
	const std::lock_guard lock(mutex_);
	if (change(db_, "UPDATE worker_assignments SET step=?, key_hash=?, updated_at=? WHERE attempt_id=? AND step IN (?,?)", name(Step::Claimed), lapilli::crypto::sha256_hex(key), now_ms_(), attempt_id,
			name(Step::Claiming), name(Step::Claimed)) != 1) {
		throw std::runtime_error("worker store: the claimed assignment is gone");
	}
}

bool Store::holds(const std::string& attempt_id, const std::string& key) {
	const std::lock_guard lock(mutex_);
	const auto hash = text(db_, "SELECT COALESCE(key_hash,'') FROM worker_assignments WHERE attempt_id=?", attempt_id);
	return hash && !hash->empty() && lapilli::crypto::constant_time_equal(*hash, lapilli::crypto::sha256_hex(key));
}

bool Store::claimed_with(const std::string& attempt_id, const std::string& nonce) {
	const std::lock_guard lock(mutex_);
	const auto hash = text(db_, "SELECT COALESCE(nonce_hash,'') FROM worker_assignments WHERE attempt_id=? AND key_hash IS NOT NULL", attempt_id);
	return hash && !hash->empty() && lapilli::crypto::constant_time_equal(*hash, lapilli::crypto::sha256_hex(nonce));
}

std::string Store::target_of(const std::string& attempt_id) {
	const std::lock_guard lock(mutex_);
	return text(db_, "SELECT target FROM worker_assignments WHERE attempt_id=?", attempt_id).value_or("");
}

bool Store::keep(const std::string& attempt_id, const std::string& body) {
	const std::lock_guard lock(mutex_);
	const auto hash = lapilli::crypto::sha256_hex(body);
	change(db_, "INSERT OR IGNORE INTO worker_results (attempt_id, body_hash, body, kept_at) VALUES (?,?,?,?)", attempt_id, hash, body, now_ms_());
	return text(db_, "SELECT body_hash FROM worker_results WHERE attempt_id=?", attempt_id) == hash;
}

void Store::delivered(const std::string& attempt_id) {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	lapilli::sqlite::Transaction tx(db_);
	change(db_, "UPDATE worker_results SET body=NULL, refused=NULL, delivered_at=? WHERE attempt_id=?", now, attempt_id);
	change(db_, "UPDATE worker_assignments SET step=?, updated_at=? WHERE attempt_id=?", name(Step::Ended), now, attempt_id);
	tx.commit();
}

void Store::rejected(const std::string& attempt_id, const std::string& why) {
	const std::lock_guard lock(mutex_);
	change(db_, "UPDATE worker_results SET refused=? WHERE attempt_id=? AND body IS NOT NULL", why, attempt_id);
}

std::vector<KeptResult> Store::undelivered() {
	const std::lock_guard lock(mutex_);
	std::vector<KeptResult> out;
	auto statement = db_.prepare("SELECT attempt_id, body FROM worker_results WHERE body IS NOT NULL AND refused IS NULL ORDER BY kept_at, rowid LIMIT 100");
	statement.for_each([&out](const lapilli::sqlite::Statement& row) { out.push_back({row.column_text(0), row.column_text(1)}); });
	return out;
}

Store::Counts Store::counts() {
	const std::lock_guard lock(mutex_);
	return {.undelivered = count(db_, "SELECT COUNT(*) FROM worker_results WHERE body IS NOT NULL AND refused IS NULL"),
		.rejected = count(db_, "SELECT COUNT(*) FROM worker_results WHERE refused IS NOT NULL"),
		.unsure = count(db_, "SELECT COUNT(*) FROM worker_assignments WHERE step='unsure'"),
		.running = count(db_, "SELECT COUNT(*) FROM worker_assignments WHERE step IN ('claiming','claimed') AND attempt_id NOT IN (SELECT attempt_id FROM worker_results)")};
}

} // namespace concordia::worker
