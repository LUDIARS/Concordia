// Domain: chat-platforms
#include "notify/discord_config.hpp"

namespace concordia::notify {

void ensure_discord_config_schema(lapilli::sqlite::Database& db) {
	db.exec("CREATE TABLE IF NOT EXISTS discord_config (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
}

DiscordConfigRepository::DiscordConfigRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::optional<std::string> DiscordConfigRepository::get(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT value FROM discord_config WHERE key = ?");
	statement.bind_all(key);
	return statement.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
}

void DiscordConfigRepository::set(const std::string& key, const std::string& value) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("INSERT INTO discord_config (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
	statement.bind_all(key, value);
	statement.run();
}

bool DiscordConfigRepository::compare_and_swap(const std::string& key, const std::optional<std::string>& expected,
	const std::optional<std::string>& value) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto read = db_.prepare("SELECT value FROM discord_config WHERE key = ?");
	read.bind_all(key);
	const auto current = read.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
	if (current != expected) return false;
	if (value) {
		auto write = db_.prepare("INSERT INTO discord_config (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
		write.bind_all(key, *value);
		write.run();
	} else {
		auto remove = db_.prepare("DELETE FROM discord_config WHERE key = ?");
		remove.bind_all(key);
		remove.run();
	}
	tx.commit();
	return true;
}

} // namespace concordia::notify
