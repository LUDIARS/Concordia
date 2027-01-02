// Domain: web-access
#include "web_sso/link_store.hpp"
#include "web_sso/session.hpp"

#include <string_view>

namespace concordia::web_sso {

using lapilli::Json;

namespace {

constexpr const char* kTable = R"(CREATE TABLE cernere_link (
	id INTEGER PRIMARY KEY CHECK (id = 1), cernere_url TEXT NOT NULL, public_host TEXT NOT NULL, project_key TEXT NOT NULL,
	client_id TEXT NOT NULL, client_secret TEXT NOT NULL, linked_by TEXT NOT NULL, linked_at INTEGER NOT NULL))";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "cernere_link", kTable);
	org::ensure_table(db, "cernere_pending", "CREATE TABLE cernere_pending (id INTEGER PRIMARY KEY CHECK (id = 1))");
	return db;
}

bool canonical_id(std::string_view id) {
	if (id.size() != 36 || id[14] < '1' || id[14] > '8' || std::string_view("89ab").find(id[19]) == std::string_view::npos) return false;
	for (std::size_t i = 0; i < id.size(); ++i) {
		const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		if (dash ? id[i] != '-' : std::string_view("0123456789abcdef").find(id[i]) == std::string_view::npos) return false;
	}
	return true;
}

bool matches_or_empty(org::Tx& tx, const LinkPlace& place) {
	if (!canonical_id(place.owner_id) || place.public_host.empty() || place.cernere_url.empty()) return false;
	const auto row = tx.first("SELECT cernere_url, public_host, linked_by FROM cernere_link WHERE id = 1");
	return !row || (row->at("cernere_url") == place.cernere_url && row->at("public_host") == place.public_host && row->at("linked_by") == place.owner_id);
}

} // namespace

LinkStore::LinkStore(lapilli::sqlite::Database db, shared::SecretBox box) : store_(with_schema(std::move(db)), {"id", "linked_at"}), box_(std::move(box)) {}

std::optional<LinkCredentials> LinkStore::load(const LinkPlace& place) {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT project_key, client_id, client_secret, linked_by FROM cernere_link WHERE id = 1 AND cernere_url = ? AND public_host = ?", {place.cernere_url, place.public_host});
	});
	if (!row || row->at("linked_by") == "" || (!place.owner_id.empty() && row->at("linked_by") != place.owner_id)) return std::nullopt;
	auto secret = box_.decrypt(row->at("client_secret").get<std::string>());
	if (!secret) return std::nullopt;
	return LinkCredentials{row->at("project_key").get<std::string>(), row->at("client_id").get<std::string>(), std::move(*secret), row->at("linked_by").get<std::string>()};
}

bool LinkStore::may_link(const LinkPlace& place) {
	return store_.read([&](org::Tx& tx) { return matches_or_empty(tx, place); });
}

void LinkStore::begin_exchange(const LinkPlace& place) {
	store_.write([&](org::Tx& tx) {
		if (!matches_or_empty(tx, place)) throw CernereRejected("Link owner missing or inconsistent");
		if (tx.first("SELECT id FROM cernere_pending WHERE id=1")) throw CernereUnavailable("Exchange needs reconciliation");
		return tx.exec("INSERT INTO cernere_pending(id) VALUES(1)");
	});
}

void LinkStore::definitely_refused() {
	store_.write([](org::Tx& tx) { return tx.exec("DELETE FROM cernere_pending WHERE id=1"); });
}

LinkCredentials LinkStore::save(const LinkPlace& place, LinkCredentials c, std::int64_t now_ms) {
	const auto sealed = box_.encrypt(c.client_secret);
	store_.write([&](org::Tx& tx) {
		if (c.linked_by != place.owner_id || !matches_or_empty(tx, place)) throw CernereRejected("Cernere link owner or host mismatch");
		tx.exec("DELETE FROM cernere_pending WHERE id=1");
		return tx.exec("INSERT INTO cernere_link (id, cernere_url, public_host, project_key, client_id, client_secret, linked_by, linked_at) VALUES (1, ?, ?, ?, ?, ?, ?, ?) "
		        "ON CONFLICT (id) DO UPDATE SET project_key = excluded.project_key, client_id = excluded.client_id, "
		        "client_secret = excluded.client_secret, linked_at = excluded.linked_at",
			{place.cernere_url, place.public_host, c.project_key, c.client_id, sealed, c.linked_by, now_ms});
	});
	return c;
}

} // namespace concordia::web_sso
