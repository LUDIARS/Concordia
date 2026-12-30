// Domain: federation
#include "federation/sites_repo.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>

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
	"site_id", "name", "token_enc", "status", "created_at", "revoked_at", "last_connected_at", "last_seen_at", "site_version", "platform",
};

} // namespace

SitesRepo::SitesRepo(lapilli::sqlite::Database db, shared::SecretBox box, std::function<std::int64_t()> now_sec)
	: db_(std::move(db)), box_(std::move(box)), now_sec_(std::move(now_sec)) {
	lapilli::sqlite::Transaction tx(db_);
	const auto columns = db_.table_columns("federation_sites");
	if (columns.empty()) {
		db_.exec(kCreate);
		has_departments_ = has_villa_pc_id_ = true;
	} else {
		has_departments_ = std::find(columns.begin(), columns.end(), "departments") != columns.end();
		has_villa_pc_id_ = std::find(columns.begin(), columns.end(), "villa_pc_id") != columns.end();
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

namespace {

//TS 版 decodeDepartments: 文字列だけを順に、重複を除いて
std::vector<std::string> decode_departments(const std::string& text) {
	std::vector<std::string> out;
	const auto parsed = lapilli::json::try_parse(text);
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (!item.is_string()) continue;
		auto value = item.get<std::string>();
		if (std::find(out.begin(), out.end(), value) == out.end()) out.push_back(std::move(value));
	}
	return out;
}

} // namespace

std::vector<SiteRow> SitesRepo::list() const {
	std::lock_guard lock(mutex_);
	const std::string sql = std::string("SELECT site_id, name, status, created_at, revoked_at, last_connected_at, last_seen_at, site_version, platform, ")
		+ (has_villa_pc_id_ ? "villa_pc_id" : "NULL") + ", " + (has_departments_ ? "departments" : "NULL")
		+ " FROM federation_sites ORDER BY created_at, site_id";
	auto stmt = db_.prepare(sql);
	std::vector<SiteRow> rows;
	stmt.for_each([&rows](const Statement& s) {
		SiteRow row;
		row.site_id = s.column_text(0);
		row.name = s.column_optional<std::string>(1);
		row.status = s.column_text(2);
		row.created_at = s.column_int64(3);
		row.revoked_at = s.column_optional<std::int64_t>(4);
		row.last_connected_at = s.column_optional<std::int64_t>(5);
		row.last_seen_at = s.column_optional<std::int64_t>(6);
		row.site_version = s.column_optional<std::string>(7);
		row.platform = s.column_optional<std::string>(8);
		row.villa_pc_id = s.column_optional<std::string>(9);
		if (const auto departments = s.column_optional<std::string>(10)) row.departments = decode_departments(*departments);
		rows.push_back(std::move(row));
	});
	return rows;
}

std::optional<std::string> SitesRepo::create(const std::string& site_id, const std::optional<std::string>& name) {
	std::string token = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	std::lock_guard lock(mutex_);
	//同じ ID の登録が並んでも、後の方は主キーで弾かれて nullopt になる
	auto stmt = db_.prepare("INSERT INTO federation_sites (site_id, name, token_enc, status, created_at) VALUES (?, ?, ?, 'active', ?) "
		"ON CONFLICT(site_id) DO NOTHING");
	stmt.bind_all(site_id, name, box_.encrypt(token), now_sec_());
	stmt.run();
	if (db_.changes() == 0) {
		lapilli::crypto::cleanse(token);
		return std::nullopt;
	}
	return token;
}

bool SitesRepo::revoke(const std::string& site_id) {
	std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("UPDATE federation_sites SET status = 'revoked', revoked_at = ? WHERE site_id = ? AND status = 'active'");
	stmt.bind_all(now_sec_(), site_id);
	stmt.run();
	return db_.changes() > 0;
}

} // namespace concordia::federation
