// Domain: federation-join
// @implements SPEC-CC-FEDERATION-JOIN-BOOK
#include "federation_join/book.hpp"

#include "federation/protocol.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace concordia::federation_join {

using org::Json;

namespace {

constexpr const char* kTable = R"(CREATE TABLE federation_joins (
	id TEXT PRIMARY KEY, site_id TEXT NOT NULL, name TEXT NOT NULL, platform TEXT NOT NULL, version TEXT NOT NULL, scope TEXT NOT NULL, code TEXT NOT NULL,
	poll_challenge TEXT NOT NULL UNIQUE, claim_challenge TEXT NOT NULL UNIQUE, claim_id_sha256 TEXT, state TEXT NOT NULL, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL,
	decided_by TEXT, decided_at INTEGER, claimed_at INTEGER, connected_at INTEGER, ended_by TEXT, ended_at INTEGER);
CREATE INDEX idx_federation_joins_state ON federation_joins(state, expires_at))";
constexpr std::string_view kLetters = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";	//見間違えやすい字を除いた 32 字
constexpr std::size_t kMaxKey = 128;
constexpr std::int64_t kListed = 100;

constexpr std::array<std::pair<State, const char*>, 9> kStates = {{{State::pending, "pending"}, {State::approved, "approved"}, {State::claimed, "claimed"}, {State::denied, "denied"}, {State::cancelled, "cancelled"}, {State::expired, "expired"},
	{State::unused, "unused"}, {State::replaced, "replaced"}, {State::revoked, "revoked"}}};

//知らない状態は、使えない側に倒す
State state_of(const std::string& name) {
	const auto found = std::ranges::find_if(kStates, [&](const auto& pair) { return name == pair.second; });
	return found == kStates.end() ? State::revoked : found->first;
}

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "federation_joins", kTable);
	return db;
}

std::string new_code() {
	std::string out;
	for (const char byte : lapilli::crypto::random_bytes(8)) {
		if (out.size() == 4) out += '-';
		out += kLetters[static_cast<unsigned char>(byte) % kLetters.size()];
	}
	return out;
}
//人が打った物。小文字・空白・区切りの違いは気にしない
std::string plain_code(std::string_view text) {
	std::string out;
	for (char c : text.substr(0, 40)) {
		if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
		if (kLetters.find(c) != std::string_view::npos) out += c;
	}
	return out;
}
//256 ビットの乱数の鍵なので、SHA-256 で引く。平文は比べない
std::string challenge(std::string_view key) { return lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(key)); }
bool is_key(std::string_view key) { return key.size() >= 43 && key.size() <= kMaxKey; }
bool is_challenge(const std::string& text) { return text.size() == 43 && text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos; }
//画面に出す短い文。改行などの制御文字と、向きを変える字は受けない
bool is_line(const std::string& text, std::size_t max) {
	if (lapilli::text::js_length(text) > max || !lapilli::text::is_valid_utf8(text)) return false;
	if (std::ranges::any_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; })) return false;
	return std::ranges::none_of(std::array{"\u202a", "\u202b", "\u202c", "\u202d", "\u202e", "\u2066", "\u2067", "\u2068", "\u2069", "\u200e", "\u200f"}, [&](const char* mark) { return text.find(mark) != std::string::npos; });
}

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }

//渡した資格を、同じ DB の登録簿の側でも終わらせる (federation::SitesRepo::revoke と同じ行)。時刻は秒
void end_site(org::Tx& tx, const std::string& site_id, std::int64_t now) {
	tx.exec("UPDATE federation_sites SET status = 'revoked', revoked_at = ? WHERE site_id = ? AND status = 'active' AND scope IS NOT NULL", {now / 1000, site_id});
}

Join join_of(const Json& row) {
	return {.id = text(row, "id"), .site_id = text(row, "site_id"), .name = text(row, "name"), .platform = text(row, "platform"), .version = text(row, "version"), .scope = text(row, "scope"), .code = text(row, "code"), .state = state_of(text(row, "state")),
		.created_at = number(row, "created_at"), .expires_at = number(row, "expires_at"), .decided_by = text(row, "decided_by"), .decided_at = number(row, "decided_at"), .claimed_at = number(row, "claimed_at"), .connected_at = number(row, "connected_at"),
		.ended_by = text(row, "ended_by"), .ended_at = number(row, "ended_at")};
}

} // namespace

const char* state_name(State state) {
	return std::ranges::find_if(kStates, [&](const auto& pair) { return pair.first == state; })->second;
}

std::optional<std::string> wrong_with(const Ask& ask) {
	if (!federation::is_site_id(ask.site_id)) return "invalid_site_id";
	if (lapilli::text::js_trim(ask.name).empty() || !is_line(ask.name, 60)) return "invalid_name";
	if (!is_line(ask.platform, 40) || !is_line(ask.version, 60)) return "invalid_body";
	if (!is_challenge(ask.poll_challenge) || !is_challenge(ask.claim_challenge) || ask.poll_challenge == ask.claim_challenge) return "invalid_challenge";
	return std::nullopt;
}

Book::Book(lapilli::sqlite::Database db, federation::SitesRepo& sites, org::Clock clock)
	: store_(with_schema(std::move(db)), {"created_at", "expires_at", "decided_at", "claimed_at", "connected_at", "ended_at", "open"}), sites_(sites), clock_(std::move(clock)) {
	sites_.open_scopes();
}

void Book::expire(org::Tx& tx) const {
	const auto now = clock_.now_ms();
	tx.exec("UPDATE federation_joins SET state = 'expired', ended_at = ? WHERE state IN ('pending', 'approved') AND expires_at <= ?", {now, now});
}

std::expected<Join, std::string> Book::apply(const Ask& ask) {
	if (auto wrong = wrong_with(ask)) return std::unexpected(std::move(*wrong));
	return store_.write([&](org::Tx& tx) -> std::expected<Join, std::string> {
		expire(tx);
		const auto same = tx.query("SELECT * FROM federation_joins WHERE poll_challenge = ? OR claim_challenge = ?", {ask.poll_challenge, ask.claim_challenge});
		if (!same.empty()) {
			const auto& row = same.front();
			const bool again = same.size() == 1 && text(row, "poll_challenge") == ask.poll_challenge && text(row, "claim_challenge") == ask.claim_challenge && text(row, "site_id") == ask.site_id && text(row, "name") == ask.name;
			if (again && text(row, "state") == "pending") return join_of(row);
			return std::unexpected("challenge_used");
		}
		if (number(*tx.first("SELECT COUNT(*) AS open FROM federation_joins WHERE state IN ('pending', 'approved')"), "open") >= static_cast<std::int64_t>(kMaxOpen)) return std::unexpected("too_many_joins");
		const auto id = "join_" + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(16));
		const auto now = clock_.now_ms();
		tx.exec("INSERT INTO federation_joins (id, site_id, name, platform, version, scope, code, poll_challenge, claim_challenge, state, created_at, expires_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?)",
			{id, ask.site_id, ask.name, ask.platform, ask.version, kScopeConnect, new_code(), ask.poll_challenge, ask.claim_challenge, now, now + kPendingMs});
		return join_of(*tx.first("SELECT * FROM federation_joins WHERE id = ?", {id}));
	});
}

std::optional<Join> Book::poll(const std::string& id, std::string_view poll_key) {
	if (!is_key(poll_key)) return std::nullopt;
	return store_.write([&](org::Tx& tx) -> std::optional<Join> {
		expire(tx);
		const auto row = tx.first("SELECT * FROM federation_joins WHERE id = ? AND poll_challenge = ?", {id, challenge(poll_key)});
		return row ? std::optional(join_of(*row)) : std::nullopt;
	});
}

std::expected<Claimed, std::string> Book::claim(const std::string& id, std::string_view claim_key, std::string_view claim_id) {
	if (!is_key(claim_key) || claim_id.size() < 16 || claim_id.size() > kMaxKey) return std::unexpected("unknown_join");
	const auto proof = challenge(claim_key);
	const auto receipt = lapilli::crypto::sha256_hex(claim_id);
	const auto read = [&](org::Tx& tx) { return tx.first("SELECT * FROM federation_joins WHERE id = ? AND claim_challenge = ?", {id, proof}); };
	const auto row = store_.write([&](org::Tx& tx) {
		expire(tx);
		return read(tx);
	});
	if (!row) return std::unexpected("unknown_join");
	const auto join = join_of(*row);
	const auto now = clock_.now_ms();
	if (join.state == State::claimed) {
		//送り直し。つながった後と、別の番号の受け取りには返さない
		if (text(*row, "claim_id_sha256") != receipt || join.connected_at != 0 || now - join.claimed_at > kRepeatMs) return std::unexpected("already_claimed");
		auto token = sites_.joined_token(join.site_id);
		return token ? std::expected<Claimed, std::string>(Claimed{join, std::move(*token), true}) : std::unexpected("already_claimed");
	}
	if (join.state == State::pending) return std::unexpected("not_approved");
	if (join.state != State::approved) return std::unexpected(std::string(state_name(join.state)));
	//拠点の登録と、この申請を「渡した」にするのは、同じ transaction。重なった受け取りは、後の方が 0 行になって何も残らない
	auto token = sites_.issue_joined(join.site_id, join.name, join.scope, [&](lapilli::sqlite::Database& db) {
		auto old = db.prepare("UPDATE federation_joins SET state = 'replaced', ended_at = ? WHERE site_id = ? AND state = 'claimed'");
		old.bind_all(now, join.site_id);
		old.run();
		auto mine = db.prepare("UPDATE federation_joins SET state = 'claimed', claimed_at = ?, claim_id_sha256 = ?, expires_at = ? WHERE id = ? AND state = 'approved' AND expires_at > ?");
		mine.bind_all(now, receipt, now + kFirstLinkMs, join.id, now);
		mine.run();
		return db.changes() == 1;
	});
	if (!token) return std::unexpected(taken(join.site_id) ? "site_taken" : "already_claimed");
	const auto after = store_.read(read);
	return Claimed{after ? join_of(*after) : join, std::move(*token), false};
}

bool Book::cancel(const std::string& id, std::string_view poll_key) {
	if (!is_key(poll_key)) return false;
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE federation_joins SET state = 'cancelled', ended_at = ? WHERE id = ? AND poll_challenge = ? AND state IN ('pending', 'approved')", {clock_.now_ms(), id, challenge(poll_key)}) == 1;
	});
}

std::expected<Join, std::string> Book::approve(const std::string& id, std::string_view code, const std::string& by, std::optional<std::int64_t> until_ms) {
	return store_.write([&](org::Tx& tx) -> std::expected<Join, std::string> {
		expire(tx);
		const auto row = tx.first("SELECT * FROM federation_joins WHERE id = ? AND state = 'pending'", {id});
		if (!row) return std::unexpected("not_found_or_done");
		const auto join = join_of(*row);
		if (!lapilli::crypto::constant_time_equal(plain_code(join.code), plain_code(code))) return std::unexpected("wrong_code");
		if (taken(join.site_id)) return std::unexpected("site_taken");
		const auto now = clock_.now_ms();
		if (until_ms && (now >= *until_ms || join.scope != kScopeConnect)) return std::unexpected("approval_expired");
		if (tx.exec("UPDATE federation_joins SET state = 'approved', decided_by = ?, decided_at = ?, expires_at = ? WHERE id = ? AND state = 'pending' AND expires_at > ?", {by, now, now + kClaimMs, id, now}) != 1)
			return std::unexpected("not_found_or_done");
		return join_of(*tx.first("SELECT * FROM federation_joins WHERE id = ?", {id}));
	});
}

bool Book::deny(const std::string& id, const std::string& by) {
	const auto now = clock_.now_ms();
	return store_.write([&](org::Tx& tx) {
		expire(tx);
		return tx.exec("UPDATE federation_joins SET state = 'denied', decided_by = ?, decided_at = ?, ended_by = ?, ended_at = ? WHERE id = ? AND state = 'pending'", {by, now, by, now, id}) == 1;
	});
}

std::optional<std::string> Book::revoke(const std::string& id, const std::string& by) {
	const auto now = clock_.now_ms();
	//登録簿も同じ transaction で終わらせる。受け取りと重なっても、どちらか片方だけが通る
	const auto before = store_.write([&](org::Tx& tx) -> std::optional<Join> {
		expire(tx);
		const auto row = tx.first("SELECT * FROM federation_joins WHERE id = ? AND state IN ('approved', 'claimed')", {id});
		if (!row) return std::nullopt;
		tx.exec("UPDATE federation_joins SET state = 'revoked', ended_by = ?, ended_at = ? WHERE id = ?", {by, now, id});
		if (text(*row, "state") == "claimed") end_site(tx, text(*row, "site_id"), now);
		return join_of(*row);
	});
	if (!before) return std::nullopt;
	return before->state == State::claimed ? before->site_id : std::string();
}

std::optional<Join> Book::find(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM federation_joins WHERE id = ?", {id}); });
	return row ? std::optional(join_of(*row)) : std::nullopt;
}

std::vector<PendingView> Book::pending_view(std::int64_t now) {
	return store_.read([&](org::Tx& tx) {
		std::vector<PendingView> out;
		for (const auto& row : tx.query(
			"SELECT id, site_id, name, platform, version, expires_at, "
			"EXISTS(SELECT 1 FROM federation_joins c WHERE c.site_id = j.site_id AND c.state = 'claimed') AS open "
			"FROM federation_joins j WHERE state = 'pending' AND scope = 'connect' AND expires_at > ? ORDER BY created_at DESC, id", {now})) {
			out.push_back({text(row, "site_id"), text(row, "name"), text(row, "platform"), text(row, "version"), number(row, "expires_at"), number(row, "open") != 0, text(row, "id")});
		}
		return out;
	});
}

std::vector<Join> Book::list() {
	const auto rows = store_.write([&](org::Tx& tx) {
		expire(tx);
		return tx.query("SELECT * FROM federation_joins ORDER BY state IN ('pending', 'approved', 'claimed') DESC, created_at DESC, id LIMIT ?", {kListed});
	});
	std::vector<Join> out;
	out.reserve(rows.size());
	for (const auto& row : rows) out.push_back(join_of(row));
	return out;
}

bool Book::taken(const std::string& site_id) const { return sites_.find(site_id).has_value() && !sites_.scope(site_id); }

void Book::connected(const std::string& site_id) {
	(void)store_.write([&](org::Tx& tx) { return tx.exec("UPDATE federation_joins SET connected_at = ? WHERE site_id = ? AND state = 'claimed' AND connected_at IS NULL", {clock_.now_ms(), site_id}); });
}

std::vector<std::string> Book::sweep() {
	const auto now = clock_.now_ms();
	const auto unused = store_.write([&](org::Tx& tx) {
		expire(tx);
		auto rows = tx.query("SELECT id, site_id FROM federation_joins WHERE state = 'claimed' AND connected_at IS NULL AND expires_at <= ?", {now});
		for (const auto& row : rows) {
			tx.exec("UPDATE federation_joins SET state = 'unused', ended_at = ? WHERE id = ?", {now, row.at("id")});
			end_site(tx, text(row, "site_id"), now);
		}
		tx.exec("DELETE FROM federation_joins WHERE ended_at IS NOT NULL AND ended_at <= ?", {now - kKeepMs});
		return rows;
	});
	std::vector<std::string> out;
	for (const auto& row : unused) out.push_back(text(row, "site_id"));
	return out;
}

} // namespace concordia::federation_join
