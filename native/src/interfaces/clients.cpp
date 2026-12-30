// Domain: http-interface
#include "interfaces/clients.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::interfaces {

namespace {

constexpr std::string_view kTokenPrefix = "cci_";
constexpr std::int64_t kKeepCallsMs = 90LL * 24 * 60 * 60 * 1000;
constexpr std::int64_t kTouchMs = 60'000;

constexpr const char* kClients = R"(CREATE TABLE interface_clients (
	id TEXT PRIMARY KEY, name TEXT NOT NULL, token_sha256 TEXT NOT NULL UNIQUE, grants TEXT NOT NULL, owner_user_id TEXT,
	created_at INTEGER NOT NULL, last_used_at INTEGER, revoked_at INTEGER))";
constexpr const char* kCalls = R"(CREATE TABLE interface_calls (
	id INTEGER PRIMARY KEY AUTOINCREMENT, client_id TEXT NOT NULL, operation TEXT NOT NULL, status INTEGER NOT NULL, called_at INTEGER NOT NULL);
CREATE INDEX idx_interface_calls_called ON interface_calls(called_at))";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "interface_clients", kClients);
	org::ensure_table(db, "interface_calls", kCalls);
	return db;
}

std::vector<std::string> grants_of(const Json& row) {
	std::vector<std::string> out;
	for (const auto& grant : lapilli::json::parse(row.at("grants").get<std::string>())) out.push_back(grant.get<std::string>());
	return out;
}

Json client_json(const Json& row) {
	return Json{{"id", row.at("id")}, {"name", row.at("name")}, {"grants", grants_of(row)}, {"owner_user_id", row.at("owner_user_id")}, {"created_at", row.at("created_at")},
		{"last_used_at", row.at("last_used_at")}, {"revoked_at", row.at("revoked_at")}};
}

} // namespace

bool is_grant(std::string_view text) {
	const auto colon = text.find(':');
	if (colon == std::string_view::npos) return false;
	const auto level = parse_level(text.substr(colon + 1));
	if (!level || *level == Level::Human) return false;
	const auto group = text.substr(0, colon);
	const auto known = groups();
	return group == "*" || std::find(known.begin(), known.end(), group) != known.end();
}

bool Client::allows(const Operation& operation) const {
	if (operation.level == Level::Human || !operation.web_only.empty()) return false;
	const std::string level = level_name(operation.level);
	return std::any_of(grants.begin(), grants.end(), [&](const std::string& grant) { return grant == operation.group + ":" + level || grant == "*:" + level; });
}

ClientStore::ClientStore(lapilli::sqlite::Database db, org::Clock clock)
	: store_(with_schema(std::move(db)), {"created_at", "last_used_at", "revoked_at", "called_at", "status"}), clock_(std::move(clock)) {}

ClientStore::Issued ClientStore::create(const std::string& name, const std::vector<std::string>& grants, const std::optional<std::string>& owner_user_id) {
	const auto token = std::string(kTokenPrefix) + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	const auto id = clock_.id("cli_");
	auto row = store_.write([&](org::Tx& tx) {
		tx.exec("INSERT INTO interface_clients (id, name, token_sha256, grants, owner_user_id, created_at) VALUES (?, ?, ?, ?, ?, ?)",
			{id, name, lapilli::crypto::sha256_hex(token), lapilli::json::stringify(Json(grants)), org::or_null(owner_user_id), clock_.now_ms()});
		return *tx.first("SELECT * FROM interface_clients WHERE id = ?", {id});
	});
	return {client_json(row), token};
}

std::optional<Client> ClientStore::verify(const std::string& token) {
	if (!token.starts_with(kTokenPrefix) || token.size() > 200) return std::nullopt;
	//平文は比べない。256 ビットの乱数の SHA-256 で引く
	const auto hash = lapilli::crypto::sha256_hex(token);
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM interface_clients WHERE token_sha256 = ? AND revoked_at IS NULL", {hash}); });
	if (!row) return std::nullopt;
	Client out{row->at("id").get<std::string>(), row->at("name").get<std::string>(), grants_of(*row), org::text_of(*row, "owner_user_id")};
	const auto now = clock_.now_ms();
	const auto& last = row->at("last_used_at");
	if (last.is_null() || now - last.get<std::int64_t>() > kTouchMs) {
		store_.write([&](org::Tx& tx) { return tx.exec("UPDATE interface_clients SET last_used_at = ? WHERE id = ?", {now, out.id}); });
	}
	return out;
}

bool ClientStore::revoke(const std::string& id) {
	return store_.write([&](org::Tx& tx) { return tx.exec("UPDATE interface_clients SET revoked_at = ? WHERE id = ? AND revoked_at IS NULL", {clock_.now_ms(), id}); }) == 1;
}

Json ClientStore::list() {
	Json out = Json::array();
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM interface_clients ORDER BY created_at DESC, id"); })) out.push_back(client_json(row));
	return out;
}

void ClientStore::record_call(const std::string& client_id, const std::string& operation, int status) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO interface_calls (client_id, operation, status, called_at) VALUES (?, ?, ?, ?)", {client_id, operation, status, clock_.now_ms()});
	});
}

Json ClientStore::calls(std::int64_t limit) {
	Json out = Json::array();
	const auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT c.client_id, k.name, c.operation, c.status, c.called_at FROM interface_calls c LEFT JOIN interface_clients k ON k.id = c.client_id ORDER BY c.id DESC LIMIT ?", {limit});
	});
	for (const auto& row : rows) out.push_back(row);
	return out;
}

void ClientStore::sweep() {
	store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM interface_calls WHERE called_at < ?", {clock_.now_ms() - kKeepCallsMs}); });
}

} // namespace concordia::interfaces
