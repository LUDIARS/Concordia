#include "federation/sites_repo.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <vector>

namespace concordia::federation {

namespace {

using lapilli::sqlite::Statement;

//TS 版の migration (federation_sites v1 と、後から足した departments / villa_pc_id / platform) を 1 つにした形
constexpr const char* kCreate = R"SQL(
CREATE TABLE federation_sites (
  site_id            TEXT PRIMARY KEY,
  name               TEXT,
  token_enc          TEXT NOT NULL,
  status             TEXT NOT NULL DEFAULT 'active',
  created_at         INTEGER NOT NULL,
  revoked_at         INTEGER,
  last_connected_at  INTEGER,
  last_seen_at       INTEGER,
  site_version       TEXT,
  departments        TEXT NOT NULL DEFAULT '[]',
  villa_pc_id        TEXT,
  platform           TEXT
);
)SQL";

const std::vector<std::string> kRequired = {
	"site_id", "name", "token_enc", "status", "created_at", "last_connected_at", "last_seen_at", "site_version", "platform",
};

} // namespace

SitesRepo::SitesRepo(lapilli::sqlite::Database db, shared::SecretBox box, std::function<std::int64_t()> now_sec)
	: db_(std::move(db)), box_(std::move(box)), now_sec_(std::move(now_sec)) {
	lapilli::sqlite::Transaction tx(db_);
	const auto columns = db_.table_columns("federation_sites");
	if (columns.empty()) {
		db_.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw SitesSchemaError("federation_sites lacks columns: " + missing);
	}
	tx.commit();
}

std::optional<SiteRecord> SitesRepo::find(const std::string& site_id) const {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("SELECT site_id, name, status FROM federation_sites WHERE site_id = ?");
	stmt.bind_all(site_id);
	return stmt.first([](const Statement& s) {
		return SiteRecord{s.column_text(0), s.column_optional<std::string>(1), s.column_text(2)};
	});
}

bool SitesRepo::is_active(const std::string& site_id) const {
	const auto site = find(site_id);
	return site && site->status == "active";
}

bool SitesRepo::verify_token(const std::string& site_id, std::string_view supplied) const {
	if (supplied.empty()) return false;
	std::optional<std::string> enc;
	{
		std::lock_guard lock(mutex_);
		auto stmt = db_.prepare("SELECT token_enc FROM federation_sites WHERE site_id = ? AND status = 'active'");
		stmt.bind_all(site_id);
		enc = stmt.first([](const Statement& s) { return s.column_text(0); });
	}
	if (!enc) return false;
	auto expected = box_.decrypt(*enc);
	if (!expected || expected->empty()) return false;
	const bool ok = lapilli::crypto::constant_time_equal(*expected, supplied);
	lapilli::crypto::cleanse(*expected);
	return ok;
}

void SitesRepo::touch_connected(const std::string& site_id, const std::optional<std::string>& site_version, const std::optional<std::string>& platform) {
	std::lock_guard lock(mutex_);
	const auto now = now_sec_();
	auto stmt = db_.prepare("UPDATE federation_sites SET last_connected_at = ?, last_seen_at = ?, site_version = ?, platform = ? WHERE site_id = ?");
	stmt.bind_all(now, now, site_version, platform, site_id);
	stmt.run();
}

void SitesRepo::touch_seen(const std::string& site_id) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE federation_sites SET last_seen_at = ? WHERE site_id = ?");
	stmt.bind_all(now_sec_(), site_id);
	stmt.run();
}

std::string SitesRepo::create_for_test(const std::string& site_id, const std::optional<std::string>& name) {
	const std::string token = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("INSERT INTO federation_sites (site_id, name, token_enc, status, created_at) VALUES (?, ?, ?, 'active', ?)");
	stmt.bind_all(site_id, name, box_.encrypt(token), now_sec_());
	stmt.run();
	return token;
}

} // namespace concordia::federation
