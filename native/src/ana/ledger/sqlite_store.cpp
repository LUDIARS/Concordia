// Domain: ana-engine
#include "ana/ledger/sqlite_store.hpp"

namespace concordia::ana {

namespace {

using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;
using lapilli::sqlite::Transaction;
using lapilli::sqlite::TransactionMode;

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS ana_records (
  row_id INTEGER PRIMARY KEY AUTOINCREMENT,
  kind   TEXT NOT NULL,
  id     TEXT NOT NULL,
  body   TEXT NOT NULL,
  UNIQUE (kind, id)
);
CREATE TABLE IF NOT EXISTS ana_unique (
  scope TEXT NOT NULL,
  value TEXT NOT NULL,
  kind  TEXT NOT NULL,
  id    TEXT NOT NULL,
  PRIMARY KEY (scope, value)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS ana_unique_record ON ana_unique(kind, id);
CREATE TABLE IF NOT EXISTS ana_lookup (
  kind  TEXT NOT NULL,
  scope TEXT NOT NULL,
  value TEXT NOT NULL,
  id    TEXT NOT NULL,
  PRIMARY KEY (kind, scope, value, id)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS ana_lookup_record ON ana_lookup(kind, id);
CREATE TABLE IF NOT EXISTS ana_history (
  seq  INTEGER PRIMARY KEY AUTOINCREMENT,
  at   INTEGER NOT NULL,
  run  TEXT NOT NULL,
  kind TEXT NOT NULL,
  body TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS ana_history_run ON ana_history(run, seq);
CREATE INDEX IF NOT EXISTS ana_history_at ON ana_history(at);
CREATE TABLE IF NOT EXISTS ana_lease (
  only_row   INTEGER PRIMARY KEY CHECK (only_row = 1),
  generation INTEGER NOT NULL,
  owner      TEXT NOT NULL
);
)SQL";

Json read_body(const Statement& row) { return lapilli::json::parse(row.column_text(0)); }

class SqliteTx final : public LedgerTx {
public:
	explicit SqliteTx(Database& db) : db_(db) {}

	std::optional<Json> load(std::string_view kind, std::string_view id) override {
		return db_.prepare("SELECT body FROM ana_records WHERE kind = ? AND id = ?").bind_all(kind, id).first(read_body);
	}

	void save(std::string_view kind, std::string_view id, const Json& body, const RecordKeys& keys) override {
		db_.prepare("INSERT INTO ana_records (kind, id, body) VALUES (?, ?, ?) ON CONFLICT (kind, id) DO UPDATE SET body = excluded.body")
			.bind_all(kind, id, body.dump())
			.run();
		db_.prepare("DELETE FROM ana_unique WHERE kind = ? AND id = ?").bind_all(kind, id).run();
		db_.prepare("DELETE FROM ana_lookup WHERE kind = ? AND id = ?").bind_all(kind, id).run();
		for (const auto& [scope, value] : keys.unique) {
			if (auto held = owner(scope, value)) throw UniqueConflict(scope, *held);
			db_.prepare("INSERT INTO ana_unique (scope, value, kind, id) VALUES (?, ?, ?, ?)").bind_all(scope, value, kind, id).run();
		}
		for (const auto& [scope, value] : keys.lookup) {
			db_.prepare("INSERT OR IGNORE INTO ana_lookup (kind, scope, value, id) VALUES (?, ?, ?, ?)").bind_all(kind, scope, value, id).run();
		}
	}

	std::vector<Json> find(std::string_view kind, std::string_view scope, std::string_view value) override {
		std::vector<Json> out;
		db_.prepare("SELECT r.body FROM ana_lookup l JOIN ana_records r ON r.kind = l.kind AND r.id = l.id "
			"WHERE l.kind = ? AND l.scope = ? AND l.value = ? ORDER BY r.row_id")
			.bind_all(kind, scope, value)
			.for_each([&out](const Statement& row) { out.push_back(read_body(row)); });
		return out;
	}

	std::vector<Json> recent(std::string_view kind, std::int64_t limit) override {
		std::vector<Json> out;
		db_.prepare("SELECT body FROM ana_records WHERE kind = ? ORDER BY row_id DESC LIMIT ?").bind_all(kind, limit).for_each([&out](const Statement& row) {
			out.push_back(read_body(row));
		});
		return out;
	}

	std::optional<std::string> owner(std::string_view scope, std::string_view value) override {
		return db_.prepare("SELECT id FROM ana_unique WHERE scope = ? AND value = ?").bind_all(scope, value).first([](const Statement& row) { return row.column_text(0); });
	}

	void append(const HistoryEntry& entry) override {
		db_.prepare("INSERT INTO ana_history (at, run, kind, body) VALUES (?, ?, ?, ?)").bind_all(entry.at, entry.run, entry.kind, entry.body.dump()).run();
	}

	std::vector<HistoryEntry> history(std::string_view run, std::int64_t after_seq, std::int64_t limit) override {
		std::vector<HistoryEntry> out;
		const auto read = [&out](const Statement& row) {
			out.push_back({row.column_int64(0), row.column_int64(1), row.column_text(2), row.column_text(3), lapilli::json::parse(row.column_text(4))});
		};
		if (run.empty()) {
			db_.prepare("SELECT seq, at, run, kind, body FROM ana_history WHERE seq > ? ORDER BY seq LIMIT ?").bind_all(after_seq, limit).for_each(read);
		} else {
			db_.prepare("SELECT seq, at, run, kind, body FROM ana_history WHERE run = ? AND seq > ? ORDER BY seq LIMIT ?").bind_all(run, after_seq, limit).for_each(read);
		}
		return out;
	}

	std::vector<std::pair<std::string, std::int64_t>> history_counts(std::int64_t since) override {
		std::vector<std::pair<std::string, std::int64_t>> out;
		db_.prepare("SELECT kind, COUNT(*) FROM ana_history WHERE at >= ? GROUP BY kind ORDER BY kind").bind_all(since).for_each([&out](const Statement& row) {
			out.emplace_back(row.column_text(0), row.column_int64(1));
		});
		return out;
	}

	Lease lease() override {
		return db_.prepare("SELECT generation, owner FROM ana_lease WHERE only_row = 1")
			.first([](const Statement& row) { return Lease{row.column_int64(0), row.column_text(1)}; })
			.value_or(Lease{});
	}
	void set_lease(const Lease& lease) override {
		db_.prepare("INSERT INTO ana_lease (only_row, generation, owner) VALUES (1, ?, ?) "
			"ON CONFLICT (only_row) DO UPDATE SET generation = excluded.generation, owner = excluded.owner")
			.bind_all(lease.generation, lease.owner)
			.run();
	}

private:
	Database& db_;
};

} // namespace

SqliteLedgerStore::SqliteLedgerStore(Database db) : db_(std::move(db)) { db_.exec(kSchema); }

void SqliteLedgerStore::transact(const std::function<void(LedgerTx&)>& body) {
	const std::scoped_lock lock(mutex_);
	Transaction transaction(db_, TransactionMode::immediate);
	SqliteTx tx(db_);
	body(tx);
	transaction.commit();
}

} // namespace concordia::ana
