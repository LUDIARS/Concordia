// Domain: configuration
#include "settings/config_tables.hpp"

#include <algorithm>

namespace concordia::settings {

namespace {

std::string table_of(SettingStore store) {
	return store == SettingStore::Meta ? "schema_meta" : std::string(store_name(store)) + "_config";
}

std::size_t index_of(SettingStore store) {
	return static_cast<std::size_t>(std::find(kSettingStores.begin(), kSettingStores.end(), store) - kSettingStores.begin());
}

std::string decode(const shared::SecretBox* box, const std::string& key, const std::string& stored) {
	if (!shared::is_encrypted(stored)) return stored;
	if (!box) throw ConfigTableError("secret key is not available to read persisted setting: " + key);
	auto plain = box->decrypt(stored);
	if (!plain) throw ConfigTableError("cannot decrypt persisted setting: " + key);
	return std::move(*plain);
}

} // namespace

class ConfigTables::TransactionOps final : public ConfigOps {
public:
	TransactionOps(lapilli::sqlite::Database& db, const shared::SecretBox* box) : db_(db), box_(box) {}

	[[nodiscard]] std::optional<std::string> get(SettingStore store, const std::string& key) const override {
		auto stmt = db_.prepare("SELECT value FROM " + table_of(store) + " WHERE key = ?");
		stmt.bind_all(key);
		const auto stored = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
		if (!stored) return std::nullopt;
		return decode(box_, key, *stored);
	}

	void set(SettingStore store, const std::string& key, const std::string& value) override {
		if (!box_) throw ConfigTableError("secret box (CONCORDIA_SECRET_KEY) is not configured");
		auto stmt = db_.prepare("INSERT INTO " + table_of(store) + " (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
		stmt.bind_all(key, box_->encrypt(value));
		stmt.run();
	}

	void remove(SettingStore store, const std::string& key) override {
		auto stmt = db_.prepare("DELETE FROM " + table_of(store) + " WHERE key = ?");
		stmt.bind_all(key);
		stmt.run();
	}

private:
	lapilli::sqlite::Database& db_;
	const shared::SecretBox* box_;
};

ConfigTables::ConfigTables(lapilli::sqlite::Database db, std::optional<shared::SecretBox> box) : db_(std::move(db)), box_(std::move(box)) {
	for (const auto store : kSettingStores) {
		const auto table = table_of(store);
		const auto columns = db_.table_columns(table);
		if (columns.empty()) {
			db_.exec("CREATE TABLE IF NOT EXISTS " + table + " (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
			continue;
		}
		for (const char* name : {"key", "value"}) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) throw ConfigTableError(table + " lacks column: " + name);
		}
	}
}

std::optional<std::string> ConfigTables::Snapshot::get(SettingStore store, const std::string& key) const {
	const auto& rows = rows_[index_of(store)];
	const auto it = rows.find(key);
	if (it == rows.end()) return std::nullopt;
	return decode(box_, key, it->second);
}

ConfigTables::Snapshot ConfigTables::snapshot() {
	Snapshot out;
	out.box_ = box_ ? &*box_ : nullptr;
	const std::lock_guard lock(mutex_);
	//5 つの表を同じ時点で読む
	lapilli::sqlite::Transaction tx(db_, lapilli::sqlite::TransactionMode::deferred);
	for (const auto store : kSettingStores) {
		auto& rows = out.rows_[index_of(store)];
		auto stmt = db_.prepare("SELECT key, value FROM " + table_of(store));
		stmt.for_each([&rows](const lapilli::sqlite::Statement& s) { rows[s.column_text(0)] = s.column_text(1); });
	}
	tx.commit();
	return out;
}

void ConfigTables::transaction(const std::function<void(ConfigOps& ops)>& update) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_, lapilli::sqlite::TransactionMode::immediate);
	TransactionOps ops(db_, box_ ? &*box_ : nullptr);
	update(ops);
	tx.commit();
}

} // namespace concordia::settings
