// Domain: worker-gate
// @implements SPEC-CC-WORKER-GATE-TOKENS
#include "worker_gate/tokens.hpp"

#include "chain/run_relay_contract.hpp"
#include "federation/protocol.hpp"
#include "shared/iso_time.hpp"
#include "worker_gate/wire.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <utility>

namespace concordia::worker_gate {

using lapilli::Json;

namespace {

constexpr std::size_t kMaxWorkers = 50;
constexpr std::size_t kMaxSites = 50;
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kUsedEveryMs = 60'000;
constexpr const char* kLive = "ended_at IS NULL AND expires_at>?";

constexpr const char* kSchema = "CREATE TABLE worker_tokens (id TEXT PRIMARY KEY, worker TEXT NOT NULL, sites TEXT NOT NULL, token_sha256 TEXT NOT NULL UNIQUE, issued_by TEXT NOT NULL, "
								"issued_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, last_used_at INTEGER, ended_at INTEGER, ended_by TEXT, thinking INTEGER NOT NULL DEFAULT 0, loop_site TEXT, reviews INTEGER NOT NULL DEFAULT 0)";

void ensure_schema(lapilli::sqlite::Database& db) {
	//欄を足す前に作られた表。前に出した物には任せない。ensure_table は列の足りない表を断るので、先に足す
	const auto columns = db.table_columns("worker_tokens");
	for (const auto& [name, type] : {std::pair{"thinking", "INTEGER NOT NULL DEFAULT 0"}, std::pair{"loop_site", "TEXT"}, std::pair{"reviews", "INTEGER NOT NULL DEFAULT 0"}}) {
		if (!columns.empty() && std::ranges::find(columns, name) == columns.end()) db.exec(std::string("ALTER TABLE worker_tokens ADD COLUMN ") + name + " " + type);
	}
	org::ensure_table(db, "worker_tokens", kSchema);
}

std::set<std::string> read_sites(const Json& row) {
	std::set<std::string> out;
	for (const auto& site : lapilli::json::parse(row.at("sites").get<std::string>())) out.insert(site.get<std::string>());
	return out;
}
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }
Trust read_trust(const Json& row) { return {.thinking = number(row, "thinking") == 1, .reviews = number(row, "reviews") == 1, .loop_site = row.at("loop_site").is_null() ? std::string() : row.at("loop_site").get<std::string>()}; }
Json time_or_null(std::int64_t at) { return at == 0 ? Json(nullptr) : Json(shared::format_iso_ms(at)); }

} // namespace

Tokens::Tokens(lapilli::sqlite::Database db, Options options)
	: store_((ensure_schema(db), std::move(db)), {"issued_at", "expires_at", "last_used_at", "ended_at", "thinking", "reviews"}), options_(std::move(options)) {
	reload();
}

void Tokens::reload() {
	const auto found = store_.read([this](org::Tx& tx) { return tx.query(std::string("SELECT * FROM worker_tokens WHERE ") + kLive, {options_.now_ms()}); });
	std::map<std::string, Row, std::less<>> next;
	for (const auto& row : found) {
		next.emplace(row.at("token_sha256").get<std::string>(),
			Row{.id = row.at("id").get<std::string>(), .worker = row.at("worker").get<std::string>(), .sites = read_sites(row), .issued_by = row.at("issued_by").get<std::string>(),
				.issued_at = number(row, "issued_at"), .expires_at = number(row, "expires_at"), .last_used_at = number(row, "last_used_at"), .trust = read_trust(row)});
	}
	const std::lock_guard lock(mutex_);
	rows_ = std::move(next);
}

std::expected<Tokens::Issued, std::string> Tokens::add(org::Tx& tx, const std::string& worker, const Json& sites, int days, const std::string& by, const Trust& trust) const {
	const auto now = options_.now_ms();
	Issued out{.token = std::string(kTokenPrefix) + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32)), .expires_at = now + (days * kDayMs)};
	tx.exec("INSERT INTO worker_tokens(id, worker, sites, token_sha256, issued_by, issued_at, expires_at, thinking, loop_site, reviews) VALUES(?,?,?,?,?,?,?,?,?,?)",
		{lapilli::crypto::random_hex(8), worker, lapilli::json::stringify(sites), lapilli::crypto::sha256_hex(out.token), by, now, out.expires_at, trust.thinking ? 1 : 0, trust.loop_site.empty() ? Json(nullptr) : Json(trust.loop_site), trust.reviews ? 1 : 0});
	return out;
}

std::expected<Tokens::Issued, std::string> Tokens::issue(const std::string& worker, const std::set<std::string>& sites, int days, const std::string& by, const Trust& trust) {
	if (!chain::is_worker_name(worker)) return std::unexpected("invalid_name");
	if (options_.taken_names.contains(worker)) return std::unexpected("name_taken");
	if (days < 1 || days > kMostTokenDays) return std::unexpected("invalid_days");
	if (sites.empty() || sites.size() > kMaxSites || !std::ranges::all_of(sites, [this](const std::string& site) { return federation::is_site_id(site) && options_.site_exists(site); })) return std::unexpected("invalid_sites");
	if (!trust.loop_site.empty() && !sites.contains(trust.loop_site)) return std::unexpected("invalid_loop_site");
	if (std::ranges::any_of(sites, [this](const std::string& site) { return options_.taken_sites.contains(site); })) return std::unexpected("site_taken");
	auto out = store_.write([&](org::Tx& tx) -> std::expected<Issued, std::string> {
		std::set<std::string> workers;
		for (const auto& row : tx.query(std::string("SELECT * FROM worker_tokens WHERE ") + kLive, {options_.now_ms()})) {
			const auto name = row.at("worker").get<std::string>();
			if (name == worker) return std::unexpected("already_issued");	//入れ替えか、取り消してから出す
			for (const auto& site : read_sites(row)) {
				if (sites.contains(site)) return std::unexpected("site_taken");
			}
			workers.insert(name);
		}
		if (workers.size() >= kMaxWorkers) return std::unexpected("too_many_workers");
		return add(tx, worker, Json(std::vector<std::string>(sites.begin(), sites.end())), days, by, trust);
	});
	reload();
	return out;
}

std::expected<Tokens::Issued, std::string> Tokens::rotate(const std::string& worker, int days, const std::string& by) {
	if (days < 1 || days > kMostTokenDays) return std::unexpected("invalid_days");
	auto out = store_.write([&](org::Tx& tx) -> std::expected<Issued, std::string> {
		const auto now = options_.now_ms();
		const auto live = tx.query(std::string("SELECT * FROM worker_tokens WHERE worker=? AND ") + kLive + " ORDER BY issued_at DESC, rowid DESC", {worker, now});
		if (live.empty() || (by == "local-control:admin" && live.front().at("issued_by") != by)) return std::unexpected("worker_not_found");
		//残すのは、今の 1 つだけ
		tx.exec("UPDATE worker_tokens SET ended_at=?, ended_by=? WHERE worker=? AND ended_at IS NULL AND id<>?", {now, by, worker, live.front().at("id")});
		tx.exec("UPDATE worker_tokens SET expires_at=min(expires_at, ?) WHERE id=?", {now + kTokenOverlapMs, live.front().at("id")});
		return add(tx, worker, lapilli::json::parse(live.front().at("sites").get<std::string>()), days, by, read_trust(live.front()));
	});
	reload();
	return out;
}

bool Tokens::revoke(const std::string& worker, const std::string& by) {
	const auto now = options_.now_ms();
	const auto changed = store_.write([&](org::Tx& tx) { return tx.exec(std::string("UPDATE worker_tokens SET ended_at=?, ended_by=? WHERE worker=? AND ") + kLive +
		" AND (? <> 'local-control:admin' OR issued_by=?)", {now, by, worker, now, by, by}); });
	reload();
	return changed > 0;
}

std::vector<std::string> Tokens::revoke_issued_by(const std::string& issuer, const std::string& by) {
	const auto now = options_.now_ms();
	std::set<std::string> ended;
	store_.write([&](org::Tx& tx) {
		for (const auto& row : tx.query(std::string("SELECT worker FROM worker_tokens WHERE issued_by=? AND ") + kLive, {issuer, now})) ended.insert(row.at("worker").get<std::string>());
		return tx.exec(std::string("UPDATE worker_tokens SET ended_at=?, ended_by=? WHERE issued_by=? AND ") + kLive, {now, by, issuer, now});
	});
	reload();
	return {ended.begin(), ended.end()};
}

std::optional<Tokens::Holder> Tokens::open(std::string_view token) {
	const auto now = options_.now_ms();
	std::optional<Holder> out;
	bool note = false;
	{
		const std::lock_guard lock(mutex_);
		const auto digest = lapilli::crypto::sha256_hex(token);
		auto found = rows_.end();
		for (auto it = rows_.begin(); it != rows_.end(); ++it) {
			if (lapilli::crypto::constant_time_equal(it->first, digest)) found = it;
		}
		if (found == rows_.end() || found->second.expires_at <= now) return std::nullopt;
		out = Holder{found->second.worker, found->second.id};
		note = now - found->second.last_used_at >= kUsedEveryMs;
		if (note) found->second.last_used_at = now;
	}
	if (note) store_.write([&](org::Tx& tx) { return tx.exec("UPDATE worker_tokens SET last_used_at=? WHERE id=?", {now, out->id}); });
	return out;
}

bool Tokens::live(const std::string& id) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	return std::ranges::any_of(rows_, [&](const auto& entry) { return entry.second.id == id && entry.second.expires_at > now; });
}

bool Tokens::serves(const std::string& worker, const std::string& site) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	return std::ranges::any_of(rows_, [&](const auto& entry) { return entry.second.worker == worker && entry.second.expires_at > now && entry.second.sites.contains(site); });
}

bool Tokens::thinks(const std::string& worker) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	return std::ranges::any_of(rows_, [&](const auto& entry) { return entry.second.worker == worker && entry.second.expires_at > now && entry.second.trust.thinking; });
}

bool Tokens::reviews(const std::string& worker) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	return std::ranges::any_of(rows_, [&](const auto& entry) { return entry.second.worker == worker && entry.second.expires_at > now && entry.second.trust.reviews; });
}

std::optional<std::string> Tokens::loop_site(const std::string& worker) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	for (const auto& [hash, row] : rows_) {
		if (row.worker == worker && row.expires_at > now && !row.trust.loop_site.empty()) return row.trust.loop_site;
	}
	return std::nullopt;
}

Json Tokens::view() {
	const auto now = options_.now_ms();
	std::map<std::string, std::vector<Row>> workers;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [hash, row] : rows_) {
			if (row.expires_at > now) workers[row.worker].push_back(row);
		}
	}
	Json out = Json::array();
	for (auto& [name, rows] : workers) {
		std::ranges::sort(rows, {}, [](const Row& row) { return std::pair(-row.issued_at, -row.expires_at); });
		const auto& newest = rows.front();
		Json row{{"service", name}, {"route", "gate"}, {"sites", std::vector<std::string>(newest.sites.begin(), newest.sites.end())}, {"tokenId", newest.id}, {"issuedBy", newest.issued_by},
			{"issuedAt", shared::format_iso_ms(newest.issued_at)}, {"expiresAt", shared::format_iso_ms(newest.expires_at)}, {"lastUsedAt", time_or_null(newest.last_used_at)}, {"thinking", newest.trust.thinking}, {"reviews", newest.trust.reviews},
			{"loopSite", newest.trust.loop_site.empty() ? Json(nullptr) : Json(newest.trust.loop_site)},
			{"previousUntil", rows.size() > 1 ? Json(shared::format_iso_ms(rows[1].expires_at)) : Json(nullptr)}};
		out.push_back(std::move(row));
	}
	return out;
}

} // namespace concordia::worker_gate
