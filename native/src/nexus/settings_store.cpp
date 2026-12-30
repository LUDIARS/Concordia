// Domain: nexus-intake
// @spec 各自の Nexus の設定を Cc で認める (v1)
#include "nexus/settings_store.hpp"

#include <lapilli/crypto.hpp>

#include <utility>

namespace concordia::nexus {

using org::Json;

namespace {

constexpr const char* kDdl = "CREATE TABLE nexus_settings_grants (site_id TEXT PRIMARY KEY, revision INTEGER NOT NULL, approved TEXT NOT NULL, approved_by TEXT, approved_at INTEGER, "
							 "received TEXT NOT NULL, received_at INTEGER, declined INTEGER NOT NULL, since INTEGER NOT NULL)";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "nexus_settings_grants", kDdl);
	return db;
}

std::optional<std::int64_t> optional_time(const Json& row, const char* column) {
	const auto& value = row.at(column);
	return value.is_null() ? std::nullopt : std::optional(value.get<std::int64_t>());
}
Json or_null(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }

SiteSettings from_row(const Json& row) {
	SiteSettings out;
	out.site_id = row.at("site_id").get<std::string>();
	out.revision = row.at("revision").get<std::int64_t>();
	out.approved = stored_grants(row.at("approved").get<std::string>());
	out.approved_by = org::text_of(row, "approved_by");
	out.approved_at = optional_time(row, "approved_at");
	out.received = stored_grants(row.at("received").get<std::string>());
	out.received_at = optional_time(row, "received_at");
	out.declined = row.at("declined") == Json(1);
	out.since = row.at("since").get<std::int64_t>();
	return out;
}

std::optional<SiteSettings> load(org::Tx& tx, const std::string& site_id) {
	const auto row = tx.first("SELECT * FROM nexus_settings_grants WHERE site_id=?", {site_id});
	return row ? std::optional(from_row(*row)) : std::nullopt;
}

void save(org::Tx& tx, const SiteSettings& site) {
	const auto text = [](const Grants& grants) { return lapilli::json::stringify(grants_json(grants)); };
	tx.exec("INSERT INTO nexus_settings_grants (site_id, revision, approved, approved_by, approved_at, received, received_at, declined, since) VALUES (?,?,?,?,?,?,?,?,?) "
			"ON CONFLICT(site_id) DO UPDATE SET revision=excluded.revision, approved=excluded.approved, approved_by=excluded.approved_by, approved_at=excluded.approved_at, "
			"received=excluded.received, received_at=excluded.received_at, declined=excluded.declined, since=excluded.since",
		{site.site_id, site.revision, text(site.approved), org::or_null(site.approved_by), or_null(site.approved_at), text(site.received), or_null(site.received_at), site.declined ? 1 : 0, site.since});
}

bool same(const Grants& a, const Grants& b) {
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) { return x.first == y.first; });
}

void clear_approval(SiteSettings& site) {
	site.approved.clear();
	site.approved_by.reset();
	site.approved_at.reset();
	++site.revision;
}

} // namespace

std::optional<std::string> SiteSettings::request_id() const {
	if (waiting().empty()) return std::nullopt;
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(Json::array({site_id, revision, grants_json(received)})));
}

SettingsStore::SettingsStore(lapilli::sqlite::Database db) : store_(with_schema(std::move(db)), {"revision", "approved_at", "received_at", "declined", "since"}) {}

SiteSettings SettingsStore::put(const std::string& site_id, const Grants& received, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		auto site = load(tx, site_id).value_or(SiteSettings{});
		site.site_id = site_id;
		const bool known = site.received_at && same(site.received, received) && !site.waiting().empty();
		auto kept = tightened(site.approved, received);
		if (!same(kept, site.approved)) {
			site.approved = std::move(kept);
			++site.revision;
		}
		site.received = received;
		site.received_at = now_ms;
		//中身が変われば、断った後でも聞き直す
		if (!known) {
			site.declined = false;
			site.since = now_ms;
		}
		save(tx, site);
		return site;
	});
}

SettingsStore::Decided SettingsStore::approve(const std::string& site_id, const std::string& request_id, const std::string& owner, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) -> Decided {
		auto site = load(tx, site_id);
		if (!site || site->request_id() != request_id) return {false, std::move(site)};
		site->approved = site->received;
		site->approved_by = owner;
		site->approved_at = now_ms;
		++site->revision;
		site->declined = false;
		save(tx, *site);
		return {true, std::move(site)};
	});
}

SettingsStore::Decided SettingsStore::decline(const std::string& site_id, const std::string& request_id, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) -> Decided {
		auto site = load(tx, site_id);
		if (!site || site->request_id() != request_id) return {false, std::move(site)};
		if (!site->declined) {
			site->declined = true;
			site->since = now_ms;
			save(tx, *site);
		}
		return {true, std::move(site)};
	});
}

std::optional<SiteSettings> SettingsStore::revoke(const std::string& site_id, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		auto site = load(tx, site_id);
		if (!site) return site;
		if (!site->approved.empty()) clear_approval(*site);
		site->declined = true;
		site->since = now_ms;
		save(tx, *site);
		return site;
	});
}

void SettingsStore::forget(const std::string& site_id) {
	store_.write([&](org::Tx& tx) {
		auto site = load(tx, site_id);
		if (!site) return false;
		clear_approval(*site);
		site->received.clear();
		site->received_at.reset();
		site->declined = false;
		save(tx, *site);
		return true;
	});
}

std::vector<std::string> SettingsStore::drop_former_owners(const std::map<std::string, std::string>& owners) {
	return store_.write([&](org::Tx& tx) {
		std::vector<std::string> out;
		for (const auto& row : tx.query("SELECT * FROM nexus_settings_grants ORDER BY site_id")) {
			auto site = from_row(row);
			const auto owner = owners.find(site.site_id);
			if (site.approved.empty() || (owner != owners.end() && site.approved_by == owner->second)) continue;
			clear_approval(site);
			//次に届いたときに、今の持ち主へ聞き直す
			site.received.clear();
			site.received_at.reset();
			site.declined = false;
			save(tx, site);
			out.push_back(site.site_id);
		}
		return out;
	});
}

std::optional<SiteSettings> SettingsStore::find(const std::string& site_id) {
	return store_.read([&](org::Tx& tx) { return load(tx, site_id); });
}

std::vector<SiteSettings> SettingsStore::list() {
	std::vector<SiteSettings> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM nexus_settings_grants ORDER BY site_id"); })) out.push_back(from_row(row));
	return out;
}

} // namespace concordia::nexus
