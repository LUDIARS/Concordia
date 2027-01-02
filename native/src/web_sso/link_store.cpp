// Domain: web-access
#include "web_sso/link_store.hpp"

namespace concordia::web_sso {

using lapilli::Json;

namespace {

constexpr const char* kTable = R"(CREATE TABLE cernere_link (
	id INTEGER PRIMARY KEY CHECK (id = 1), cernere_url TEXT NOT NULL, public_host TEXT NOT NULL, project_key TEXT NOT NULL,
	client_id TEXT NOT NULL, client_secret TEXT NOT NULL, linked_by TEXT NOT NULL, linked_at INTEGER NOT NULL))";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "cernere_link", kTable);
	return db;
}

} // namespace

LinkStore::LinkStore(lapilli::sqlite::Database db, shared::SecretBox box) : store_(with_schema(std::move(db)), {"id", "linked_at"}), box_(std::move(box)) {}

std::optional<LinkCredentials> LinkStore::load(const LinkPlace& place) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT project_key, client_id, client_secret, linked_by FROM cernere_link WHERE id = 1 AND cernere_url = ? AND public_host = ?", {place.cernere_url, place.public_host});
	});
	if (!row) return std::nullopt;
	auto secret = box_.decrypt(row->at("client_secret").get<std::string>());
	if (!secret) return std::nullopt;
	return LinkCredentials{row->at("project_key").get<std::string>(), row->at("client_id").get<std::string>(), std::move(*secret), row->at("linked_by").get<std::string>()};
}

LinkCredentials LinkStore::save(const LinkPlace& place, LinkCredentials c, std::int64_t now_ms) {
	const auto sealed = box_.encrypt(c.client_secret);
	c.linked_by = store_.write([&](org::Tx& tx) {
		//利用者の番号は Cernere ごとの物なので、別の Cernere の人は引き継がない
		const auto before = tx.first("SELECT linked_by FROM cernere_link WHERE id = 1 AND cernere_url = ?", {place.cernere_url});
		const auto person = before ? before->at("linked_by").get<std::string>() : c.linked_by;
		tx.exec("INSERT INTO cernere_link (id, cernere_url, public_host, project_key, client_id, client_secret, linked_by, linked_at) VALUES (1, ?, ?, ?, ?, ?, ?, ?) "
				"ON CONFLICT (id) DO UPDATE SET cernere_url = excluded.cernere_url, public_host = excluded.public_host, project_key = excluded.project_key, "
				"client_id = excluded.client_id, client_secret = excluded.client_secret, linked_by = excluded.linked_by, linked_at = excluded.linked_at",
			{place.cernere_url, place.public_host, c.project_key, c.client_id, sealed, person, now_ms});
		return person;
	});
	return c;
}

} // namespace concordia::web_sso
