// Domain: session-message-webui
#include "web_push/repository.hpp"

#include <algorithm>

namespace concordia::web_push {

using lapilli::sqlite::Statement;

namespace {

//TS 版の移行 58 (web-push-subscriptions) と同じ形
constexpr const char* kCreateConfig = "CREATE TABLE IF NOT EXISTS web_push_config (key TEXT PRIMARY KEY, value TEXT NOT NULL);";
constexpr const char* kCreateSubscriptions = R"SQL(
CREATE TABLE IF NOT EXISTS web_push_subscriptions (
  endpoint TEXT PRIMARY KEY, client_id TEXT NOT NULL, p256dh TEXT NOT NULL, auth TEXT NOT NULL,
  created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, fail_count INTEGER NOT NULL DEFAULT 0, disabled_at INTEGER
);
CREATE INDEX IF NOT EXISTS idx_web_push_subscriptions_client ON web_push_subscriptions(client_id, disabled_at);
)SQL";

constexpr const char* kCreateUsers = R"SQL(
CREATE TABLE IF NOT EXISTS web_push_subscription_users (
  endpoint TEXT PRIMARY KEY, client_id TEXT NOT NULL, user_id TEXT NOT NULL, bound_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_web_push_subscription_users_user ON web_push_subscription_users(user_id);
)SQL";

void require_columns(lapilli::sqlite::Database& db, const std::string& table, const std::vector<std::string>& required) {
	const auto columns = db.table_columns(table);
	std::string missing;
	for (const auto& name : required) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
	}
	if (!missing.empty()) throw WebPushSchemaError(table + " lacks columns: " + missing);
}

} // namespace

void ensure_web_push_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	if (db.table_columns("web_push_config").empty()) {
		db.exec(kCreateConfig);
	} else {
		require_columns(db, "web_push_config", {"key", "value"});
	}
	if (db.table_columns("web_push_subscriptions").empty()) {
		db.exec(kCreateSubscriptions);
	} else {
		require_columns(db, "web_push_subscriptions",
			{"endpoint", "client_id", "p256dh", "auth", "created_at", "updated_at", "fail_count", "disabled_at"});
	}
	if (db.table_columns("web_push_subscription_users").empty()) {
		db.exec(kCreateUsers);
	} else {
		require_columns(db, "web_push_subscription_users", {"endpoint", "client_id", "user_id", "bound_at"});
	}
	tx.commit();
}

WebPushRepository::WebPushRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::optional<std::string> WebPushRepository::get_config(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT value FROM web_push_config WHERE key = ?");
	stmt.bind_all(key);
	return stmt.first([](const Statement& s) { return s.column_text(0); });
}

void WebPushRepository::set_config(const std::string& key, const std::string& value) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO web_push_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
	stmt.bind_all(key, value);
	stmt.run();
}

WebPushRepository::StoredKeys WebPushRepository::load_or_create_keys_impl(const std::function<std::pair<std::string, std::string>()>& make) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	const auto read = [this](std::string_view key) {
		auto stmt = db_.prepare("SELECT value FROM web_push_config WHERE key = ?");
		stmt.bind_all(std::string(key));
		return stmt.first([](const Statement& s) { return s.column_text(0); });
	};
	auto pub = read(kVapidPublicKeyKey);
	auto priv = read(kVapidPrivateKeyKey);
	StoredKeys out;
	if (pub && priv && !pub->empty() && !priv->empty()) {
		out.public_key = std::move(*pub);
		out.private_key = std::move(*priv);
		tx.commit();
		return out;
	}
	auto made = make();
	for (const auto& [key, value] : {std::pair{kVapidPublicKeyKey, made.first}, std::pair{kVapidPrivateKeyKey, made.second}}) {
		auto stmt = db_.prepare("INSERT INTO web_push_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
		stmt.bind_all(std::string(key), value);
		stmt.run();
	}
	tx.commit();
	out.public_key = std::move(made.first);
	out.private_key = std::move(made.second);
	out.created = true;
	return out;
}

void WebPushRepository::upsert(const SubscriptionInput& input, std::int64_t now_seconds) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare(
		"INSERT INTO web_push_subscriptions(endpoint, client_id, p256dh, auth, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?) "
		"ON CONFLICT(endpoint) DO UPDATE SET client_id=excluded.client_id, p256dh=excluded.p256dh, "
		"auth=excluded.auth, updated_at=excluded.updated_at, fail_count=0, disabled_at=NULL");
	stmt.bind_all(input.endpoint, input.client_id, input.p256dh, input.auth, now_seconds, now_seconds);
	stmt.run();
	unbind_locked(input.endpoint);
	if (input.user_id) {
		auto bind = db_.prepare("INSERT INTO web_push_subscription_users(endpoint, client_id, user_id, bound_at) VALUES (?, ?, ?, ?)");
		bind.bind_all(input.endpoint, input.client_id, *input.user_id, now_seconds);
		bind.run();
	}
	tx.commit();
}

void WebPushRepository::unbind_locked(const std::string& endpoint) {
	auto stmt = db_.prepare("DELETE FROM web_push_subscription_users WHERE endpoint = ?");
	stmt.bind_all(endpoint);
	stmt.run();
}

std::vector<Subscription> WebPushRepository::list_active(const std::optional<std::string>& user_id) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(std::string("SELECT endpoint, client_id, p256dh, auth, fail_count FROM web_push_subscriptions s WHERE disabled_at IS NULL") +
		(user_id ? " AND EXISTS (SELECT 1 FROM web_push_subscription_users u WHERE u.endpoint = s.endpoint AND u.client_id = s.client_id AND u.user_id = ?)" : ""));
	if (user_id) stmt.bind_all(*user_id);
	std::vector<Subscription> out;
	stmt.for_each([&out](const Statement& s) {
		out.push_back(Subscription{s.column_text(0), s.column_text(1), s.column_text(2), s.column_text(3), s.column_int64(4)});
	});
	return out;
}

void WebPushRepository::remove(const std::string& endpoint, const std::optional<std::string>& client_id) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto stmt = db_.prepare(std::string("DELETE FROM web_push_subscriptions WHERE endpoint = ?") + (client_id ? " AND client_id = ?" : ""));
	stmt.bind_text(1, endpoint);
	if (client_id) stmt.bind_text(2, *client_id);
	if (stmt.run().changes > 0) unbind_locked(endpoint);
	tx.commit();
}

void WebPushRepository::record_success(const std::string& endpoint) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE web_push_subscriptions SET fail_count = 0 WHERE endpoint = ? AND fail_count <> 0");
	stmt.bind_all(endpoint);
	stmt.run();
}

void WebPushRepository::record_failure(const std::string& endpoint, std::int64_t now_seconds) {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare(
		"UPDATE web_push_subscriptions SET fail_count = fail_count + 1, updated_at = ?, "
		"disabled_at = CASE WHEN fail_count + 1 >= ? THEN ? ELSE disabled_at END WHERE endpoint = ?");
	stmt.bind_all(now_seconds, kDisableAfterFailures, now_seconds, endpoint);
	stmt.run();
}

std::size_t WebPushRepository::count_all() {
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT COUNT(*) FROM web_push_subscriptions");
	return static_cast<std::size_t>(stmt.first([](const Statement& s) { return s.column_int64(0); }).value_or(0));
}

} // namespace concordia::web_push
