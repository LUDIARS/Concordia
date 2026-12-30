// Domain: line-webhook-relay
#include "line_webhook/secrets.hpp"

#include "line_webhook/push.hpp"
#include "line_webhook/targets.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>

namespace concordia::line_webhook {

using lapilli::sqlite::Statement;

SchemaMetaSettings::SchemaMetaSettings(lapilli::sqlite::Database db, shared::SecretBox box) : db_(std::move(db)), box_(std::move(box)) {
	const auto columns = db_.table_columns("schema_meta");
	if (columns.empty()) {
		//TS 版 src/db/schema.ts と同じ形
		db_.exec("CREATE TABLE IF NOT EXISTS schema_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
		return;
	}
	for (const char* name : {"key", "value"}) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) throw SettingsSchemaError(std::string("schema_meta lacks column: ") + name);
	}
}

std::optional<std::string> SchemaMetaSettings::get(const std::string& key) {
	std::optional<std::string> stored;
	{
		std::lock_guard lock(mutex_);
		auto stmt = db_.prepare("SELECT value FROM schema_meta WHERE key = ?");
		stmt.bind_all(key);
		stored = stmt.first([](const Statement& s) { return s.column_text(0); });
	}
	if (!stored) return std::nullopt;
	if (!shared::is_encrypted(*stored)) return stored;
	return box_.decrypt(*stored);
}

void SchemaMetaSettings::set(const std::string& key, const std::string& value) {
	const std::string enc = box_.encrypt(value);
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO schema_meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
	stmt.bind_all(key, enc);
	stmt.run();
}

void SchemaMetaSettings::remove(const std::string& key) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM schema_meta WHERE key = ?");
	stmt.bind_all(key);
	stmt.run();
}

std::optional<std::string> MemorySettings::get(const std::string& key) {
	std::lock_guard lock(mutex_);
	if (broken) return std::nullopt;
	const auto it = rows.find(key);
	if (it == rows.end()) return std::nullopt;
	return it->second;
}

void MemorySettings::set(const std::string& key, const std::string& value) {
	std::lock_guard lock(mutex_);
	rows[key] = value;
}

void MemorySettings::remove(const std::string& key) {
	std::lock_guard lock(mutex_);
	rows.erase(key);
}

bool is_channel_secret_field(std::string_view field) {
	return field == "channel_secret" || field == "channel_access_token";
}

std::string channel_secret_key(std::string_view channel, std::string_view field) {
	if (!is_name(channel)) throw std::invalid_argument("invalid line channel name");
	return "line_webhook.channel." + std::string(channel) + "." + std::string(field);
}

std::string service_key(std::string_view service, std::string_view field) {
	if (!is_name(service)) throw std::invalid_argument("invalid line service name");
	return "line_webhook.service." + std::string(service) + "." + std::string(field);
}

std::optional<std::string> read_setting(SettingsStore& store, const std::string& key) {
	try {
		auto value = store.get(key);
		if (!value || value->empty()) return std::nullopt;
		return value;
	} catch (...) {
		return std::nullopt;
	}
}

ChannelSecrets read_channel_secrets(SettingsStore& store, std::string_view channel) {
	if (!is_name(channel)) return {};
	return ChannelSecrets{read_setting(store, channel_secret_key(channel, "channel_secret")),
		read_setting(store, channel_secret_key(channel, "channel_access_token"))};
}

std::optional<std::string> read_relay_token(SettingsStore& store, std::string_view service) {
	if (!is_name(service)) return std::nullopt;
	return read_setting(store, service_key(service, "relay_token"));
}

std::optional<std::string> read_push_token_hash(SettingsStore& store, std::string_view service) {
	if (!is_name(service)) return std::nullopt;
	return read_setting(store, service_key(service, "push_token_sha256"));
}

bool read_push_enabled(SettingsStore& store, std::string_view service) {
	if (!is_name(service)) return false;
	return read_setting(store, service_key(service, "push_enabled")) == std::optional<std::string>("true");
}

void write_push_enabled(SettingsStore& store, std::string_view service, bool enabled) {
	if (enabled) store.set(service_key(service, "push_enabled"), "true");
	else store.remove(service_key(service, "push_enabled"));
}

std::string issue_push_token(SettingsStore& store, std::string_view service) {
	std::string raw = lapilli::crypto::random_bytes(32);
	std::string token = lapilli::crypto::base64url_encode(raw);
	lapilli::crypto::cleanse(raw);
	store.set(service_key(service, "push_token_sha256"), hash_push_token(token));
	return token;
}

} // namespace concordia::line_webhook
