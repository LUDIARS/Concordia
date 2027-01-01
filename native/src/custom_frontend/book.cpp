// Domain: custom-frontend
// @implements SPEC-CC-CUSTOM-FRONTEND-BOOK
#include "custom_frontend/book.hpp"

#include "worker_gate/wire.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <utility>

namespace concordia::custom_frontend {

namespace {

constexpr std::size_t kMaxApps = 200;
constexpr std::size_t kMaxAppsPerOwner = 20;
constexpr std::size_t kMaxCodes = 200;
constexpr std::size_t kPerScreen = 8;	//同じ人の同じ画面。開き直しで残った古い物から終わらせる
constexpr std::int64_t kMaxOpenDrafts = 50;
constexpr std::int64_t kSeenEveryMs = 10'000;
constexpr const char* kAccessPrefix = "ccf_";
constexpr const char* kRefreshPrefix = "ccr_";
constexpr const char* kSessionPrefix = "cfs_";
constexpr const char* kKeyPrefix = "cfk_";
constexpr std::size_t kMaxSecret = 100;

constexpr const char* kApps = R"(CREATE TABLE front_apps (
	id TEXT PRIMARY KEY, name TEXT NOT NULL, kind TEXT NOT NULL, owner_user_id TEXT NOT NULL, shared INTEGER NOT NULL, origin TEXT NOT NULL, redirect TEXT NOT NULL, grants TEXT NOT NULL, key_sha256 TEXT,
	state TEXT NOT NULL, created_at INTEGER NOT NULL, decided_by TEXT, decided_at INTEGER))";
constexpr const char* kPasses = R"(CREATE TABLE front_passes (
	id TEXT PRIMARY KEY, user_id TEXT NOT NULL, client TEXT NOT NULL, access_sha256 TEXT NOT NULL UNIQUE, access_expires_at INTEGER NOT NULL, refresh_sha256 TEXT NOT NULL UNIQUE,
	created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, last_used_at INTEGER NOT NULL, ended_at INTEGER, end_reason TEXT, ended_by TEXT))";
constexpr const char* kUsed = R"(CREATE TABLE front_used_refresh (sha256 TEXT PRIMARY KEY, pass_id TEXT NOT NULL, used_at INTEGER NOT NULL))";
constexpr const char* kConnections = R"(CREATE TABLE front_connections (
	id TEXT PRIMARY KEY, app_id TEXT NOT NULL, user_id TEXT NOT NULL, pass_id TEXT NOT NULL, session_sha256 TEXT NOT NULL UNIQUE, page TEXT NOT NULL,
	connected_at INTEGER NOT NULL, last_seen_at INTEGER NOT NULL, ended_at INTEGER, end_reason TEXT, ended_by TEXT);
CREATE INDEX idx_front_connections_live ON front_connections(ended_at, last_seen_at))";
constexpr const char* kActs = R"(CREATE TABLE front_acts (
	user_id TEXT NOT NULL, app_id TEXT NOT NULL, request_id TEXT NOT NULL, connection_id TEXT NOT NULL, operation TEXT NOT NULL, input_sha256 TEXT NOT NULL,
	status INTEGER, answer TEXT, started_at INTEGER NOT NULL, PRIMARY KEY (user_id, app_id, request_id)))";
constexpr const char* kDrafts = R"(CREATE TABLE front_drafts (
	id TEXT PRIMARY KEY, app_id TEXT NOT NULL, user_id TEXT NOT NULL, body TEXT NOT NULL, digest TEXT NOT NULL, state TEXT NOT NULL, problems INTEGER NOT NULL,
	created_at INTEGER NOT NULL, decided_by TEXT, decided_at INTEGER, uid TEXT, rev INTEGER))";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "front_apps", kApps);
	org::ensure_table(db, "front_passes", kPasses);
	org::ensure_table(db, "front_used_refresh", kUsed);
	org::ensure_table(db, "front_connections", kConnections);
	org::ensure_table(db, "front_acts", kActs);
	org::ensure_table(db, "front_drafts", kDrafts);
	return db;
}

std::string secret(const char* prefix) { return prefix + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32)); }
//256 ビットの乱数なので、SHA-256 で引く。平文は比べない
std::string digest(std::string_view text) { return lapilli::crypto::sha256_hex(text); }
bool looks_secret(std::string_view text, std::string_view prefix) { return text.starts_with(prefix) && text.size() <= kMaxSecret; }

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).is_null() ? 0 : row.at(column).get<std::int64_t>(); }

Kind kind_of(const std::string& name) { return name == "site" ? Kind::site : name == "relay" ? Kind::relay : Kind::artifact; }

App app_of(const Json& row) {
	App out{.id = text(row, "id"), .name = text(row, "name"), .kind = kind_of(text(row, "kind")), .owner = text(row, "owner_user_id"), .shared = number(row, "shared") == 1,
		.origin = text(row, "origin"), .redirect = text(row, "redirect"), .grants = {}, .keyed = !text(row, "key_sha256").empty(), .state = AppState::stopped, .created_at = number(row, "created_at"), .decided_by = text(row, "decided_by"), .decided_at = number(row, "decided_at")};
	for (const auto& grant : lapilli::json::parse(text(row, "grants"))) out.grants.push_back(grant.get<std::string>());
	//知らない状態は、使えない側に倒す
	const auto state = text(row, "state");
	if (state == "approved") out.state = AppState::approved;
	if (state == "waiting") out.state = AppState::waiting;
	return out;
}
Connection connection_of(const Json& row) {
	return {.id = text(row, "id"), .app = text(row, "app_id"), .user = text(row, "user_id"), .pass = text(row, "pass_id"), .page = text(row, "page"), .connected_at = number(row, "connected_at"), .last_seen_at = number(row, "last_seen_at")};
}
Draft draft_of(const Json& row) {
	return {.id = text(row, "id"), .app = text(row, "app_id"), .user = text(row, "user_id"), .body = lapilli::json::parse(text(row, "body")), .digest = text(row, "digest"), .state = text(row, "state"), .problems = number(row, "problems"),
		.created_at = number(row, "created_at"), .decided_by = text(row, "decided_by"), .decided_at = number(row, "decided_at"), .uid = text(row, "uid"), .rev = number(row, "rev")};
}

} // namespace

const char* kind_name(Kind kind) { return kind == Kind::site ? "site" : kind == Kind::relay ? "relay" : "artifact"; }
const char* state_name(AppState state) { return state == AppState::approved ? "approved" : state == AppState::waiting ? "waiting" : "stopped"; }

Book::Book(lapilli::sqlite::Database db, org::Clock clock)
	: store_(with_schema(std::move(db)), {"shared", "created_at", "decided_at", "access_expires_at", "expires_at", "last_used_at", "ended_at", "used_at", "connected_at", "last_seen_at", "status", "started_at", "problems", "rev", "live"}),
	  clock_(std::move(clock)) {}

std::expected<App, std::string> Book::register_app(const AppAsk& ask, const std::string& owner) {
	const auto name = lapilli::text::js_trim(ask.name);
	if (owner.empty()) return std::unexpected("login_required");
	if (name.empty() || lapilli::text::js_length(name) > 60) return std::unexpected("invalid_name");
	if (ask.grants.empty() || !std::ranges::all_of(ask.grants, is_front_grant)) return std::unexpected("invalid_grants");
	std::string origin;
	if (ask.kind != Kind::artifact) {
		const auto parsed = worker_gate::parse_gate_url(ask.origin);
		if (!parsed) return std::unexpected("invalid_origin");
		origin = parsed->base;
		const auto back = lapilli::url::parse(ask.redirect);
		//戻り先は、同じ発信元の、問い合わせも目印も無い 1 つの道だけ
		if (!back || back->origin() != origin || !back->search.empty() || !back->hash.empty() || !back->username.empty() || !back->password.empty() || back->href() != ask.redirect) return std::unexpected("invalid_redirect");
	} else if (!ask.origin.empty() || !ask.redirect.empty()) {
		return std::unexpected("invalid_origin");
	}
	std::vector<std::string> grants;
	for (const auto& grant : front_grants()) {
		if (std::ranges::find(ask.grants, grant) != ask.grants.end()) grants.push_back(grant);
	}
	return store_.write([&](org::Tx& tx) -> std::expected<App, std::string> {
		//止めた物は数えない。記録として残り、sweep が片付ける
		if (tx.query("SELECT id FROM front_apps WHERE state <> 'stopped'").size() >= kMaxApps || tx.query("SELECT id FROM front_apps WHERE state <> 'stopped' AND owner_user_id = ?", {owner}).size() >= kMaxAppsPerOwner) return std::unexpected("too_many_fronts");
		const auto id = clock_.id("front_");
		tx.exec("INSERT INTO front_apps (id, name, kind, owner_user_id, shared, origin, redirect, grants, state, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'waiting', ?)",
			{id, name, kind_name(ask.kind), owner, ask.shared ? 1 : 0, origin, ask.redirect, lapilli::json::stringify(Json(grants)), clock_.now_ms()});
		return app_of(*tx.first("SELECT * FROM front_apps WHERE id = ?", {id}));
	});
}

std::optional<App> Book::app(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM front_apps WHERE id = ?", {id}); });
	return row ? std::optional(app_of(*row)) : std::nullopt;
}

std::vector<App> Book::apps() {
	std::vector<App> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT * FROM front_apps ORDER BY created_at DESC, id"); })) out.push_back(app_of(row));
	return out;
}

bool Book::approve(const std::string& id, const std::string& by) {
	return store_.write([&](org::Tx& tx) { return tx.exec("UPDATE front_apps SET state = 'approved', decided_by = ?, decided_at = ? WHERE id = ? AND state <> 'approved'", {by, clock_.now_ms(), id}); }) == 1;
}

void Book::drop_codes(const std::function<bool(const CodeAsk&)>& which) {
	std::erase_if(codes_, [&](const auto& entry) { return which(entry.second.ask); });
}

bool Book::stop(const std::string& id, const std::string& by) {
	const std::lock_guard lock(mutex_);
	drop_codes([&](const CodeAsk& ask) { return ask.client == id; });
	return store_.write([&](org::Tx& tx) {
		const auto now = clock_.now_ms();
		const auto changed = tx.exec("UPDATE front_apps SET state = 'stopped', decided_by = ?, decided_at = ? WHERE id = ? AND state <> 'stopped'", {by, now, id});
		tx.exec("UPDATE front_connections SET ended_at = ?, end_reason = 'front_stopped', ended_by = ? WHERE app_id = ? AND ended_at IS NULL", {now, by, id});
		//その画面だけの資格も終わらせる。コネクタの資格は、ほかの画面にも使うので残す
		end_passes(tx, "client = ?", {id}, "front_stopped", by);
		return changed;
	}) == 1;
}

std::optional<std::string> Book::new_key(const std::string& id, const std::string& owner) {
	const auto key = secret(kKeyPrefix);
	const std::lock_guard lock(mutex_);
	const auto made = store_.write([&](org::Tx& tx) -> std::optional<std::string> {
		if (tx.exec("UPDATE front_apps SET key_sha256 = ? WHERE id = ? AND owner_user_id = ? AND kind = 'relay' AND state = 'approved'", {digest(key), id, owner}) != 1) return std::nullopt;
		end_passes(tx, "client = ?", {id}, "key_replaced", owner);
		return key;
	});
	if (made) drop_codes([&](const CodeAsk& ask) { return ask.client == id; });
	return made;
}

bool Book::client_ok(const std::string& client, const std::string& key) {
	if (client == kConnectorClient) return key.empty();
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT kind, key_sha256 FROM front_apps WHERE id = ? AND state = 'approved'", {client}); });
	if (!row) return false;
	if (kind_of(text(*row, "kind")) != Kind::relay) return key.empty();
	return looks_secret(key, kKeyPrefix) && text(*row, "key_sha256") == digest(key);
}

bool Book::open_origin(const std::string& origin) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT id FROM front_apps WHERE kind = 'site' AND state = 'approved' AND origin = ?", {origin}); }).has_value();
}

void Book::end_passes(org::Tx& tx, const std::string& where, const std::vector<Json>& params, const std::string& reason, const std::string& by) const {
	const auto now = clock_.now_ms();
	for (const auto& row : tx.query("SELECT id FROM front_passes WHERE ended_at IS NULL AND " + where, params)) {
		tx.exec("UPDATE front_passes SET ended_at = ?, end_reason = ?, ended_by = ? WHERE id = ?", {now, reason, by, row.at("id")});
		tx.exec("UPDATE front_connections SET ended_at = ?, end_reason = ?, ended_by = ? WHERE pass_id = ? AND ended_at IS NULL", {now, reason, by, row.at("id")});
	}
}

std::string Book::new_code(const CodeAsk& ask) {
	const auto code = secret("ccc_");
	const auto now = clock_.now_ms();
	const std::lock_guard lock(mutex_);
	std::erase_if(codes_, [&](const auto& entry) { return entry.second.expires_at <= now; });
	if (codes_.size() >= kMaxCodes) codes_.erase(std::ranges::min_element(codes_, {}, [](const auto& entry) { return entry.second.expires_at; }));
	codes_[digest(code)] = {.ask = ask, .expires_at = now + kCodeMs};
	return code;
}

std::optional<Issued> Book::redeem(const std::string& code, const std::string& client, const std::string& redirect, const std::string& verifier) {
	const auto now = clock_.now_ms();
	const std::lock_guard lock(mutex_);
	const auto found = codes_.find(digest(code));
	if (found == codes_.end()) return std::nullopt;
	const auto held = std::move(found->second);
	codes_.erase(found);	//合わなくても、もう使えない
	const auto& ask = held.ask;
	if (held.expires_at <= now || ask.client != client || ask.redirect != redirect) return std::nullopt;
	if (verifier.size() < 43 || verifier.size() > 128 || !lapilli::crypto::constant_time_equal(lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(verifier)), ask.challenge)) return std::nullopt;
	Issued out{.access = secret(kAccessPrefix), .refresh = secret(kRefreshPrefix)};
	const auto life = client == kConnectorClient ? kConnectorPassMs : kSitePassMs;
	store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO front_passes (id, user_id, client, access_sha256, access_expires_at, refresh_sha256, created_at, expires_at, last_used_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
			{clock_.id("fp_"), ask.user, client, digest(out.access), now + kAccessMs, digest(out.refresh), now, now + life, now});
	});
	return out;
}

std::optional<Issued> Book::refresh(const std::string& token, const std::string& client) {
	if (!looks_secret(token, kRefreshPrefix)) return std::nullopt;
	const auto hash = digest(token);
	return store_.write([&](org::Tx& tx) -> std::optional<Issued> {
		const auto now = clock_.now_ms();
		auto row = tx.first("SELECT * FROM front_passes WHERE refresh_sha256 = ?", {hash});
		if (!row) {
			const auto used = tx.first("SELECT * FROM front_used_refresh WHERE sha256 = ?", {hash});
			if (!used) return std::nullopt;
			if (now - number(*used, "used_at") > kRefreshGraceMs) {
				//前に替えた物がまた来た。どちらかが盗んだ物なので、両方とも止める
				end_passes(tx, "id = ?", {used->at("pass_id")}, "refresh_reused", "");
				return std::nullopt;
			}
			row = tx.first("SELECT * FROM front_passes WHERE id = ?", {used->at("pass_id")});
			if (!row) return std::nullopt;
		}
		if (!row->at("ended_at").is_null() || number(*row, "expires_at") <= now || text(*row, "client") != client) return std::nullopt;
		Issued out{.access = secret(kAccessPrefix), .refresh = secret(kRefreshPrefix)};
		tx.exec("INSERT INTO front_used_refresh (sha256, pass_id, used_at) VALUES (?, ?, ?)", {row->at("refresh_sha256"), row->at("id"), now});
		tx.exec("UPDATE front_passes SET access_sha256 = ?, access_expires_at = ?, refresh_sha256 = ?, last_used_at = ? WHERE id = ?", {digest(out.access), now + kAccessMs, digest(out.refresh), now, row->at("id")});
		return out;
	});
}

std::optional<Pass> Book::open_pass(std::string_view access) {
	if (!looks_secret(access, kAccessPrefix)) return std::nullopt;
	const auto now = clock_.now_ms();
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM front_passes WHERE access_sha256 = ? AND ended_at IS NULL AND access_expires_at > ? AND expires_at > ?", {digest(access), now, now}); });
	if (!row) return std::nullopt;
	return Pass{.id = text(*row, "id"), .user = text(*row, "user_id"), .client = text(*row, "client")};
}

bool Book::pass_live(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT id FROM front_passes WHERE id = ? AND ended_at IS NULL AND expires_at > ?", {id, clock_.now_ms()}); }).has_value();
}

void Book::end_token(const std::string& token) {
	if (token.size() > kMaxSecret) return;
	const auto hash = digest(token);
	store_.write([&](org::Tx& tx) {
		end_passes(tx, "(access_sha256 = ? OR refresh_sha256 = ?)", {hash, hash}, "signed_out", "");
		return 0;
	});
}

std::size_t Book::end_person(const std::string& user, const std::string& by) {
	const std::lock_guard lock(mutex_);
	drop_codes([&](const CodeAsk& ask) { return ask.user == user; });
	return store_.write([&](org::Tx& tx) {
		const auto count = tx.query("SELECT id FROM front_passes WHERE user_id = ? AND ended_at IS NULL", {user}).size();
		end_passes(tx, "user_id = ?", {user}, "person_revoked", by);
		return count;
	});
}

std::vector<Json> Book::people() {
	return store_.read([&](org::Tx& tx) {
		return tx.query("SELECT user_id, COUNT(*) AS live, MAX(last_used_at) AS last_used_at FROM front_passes WHERE ended_at IS NULL AND expires_at > ? GROUP BY user_id ORDER BY last_used_at DESC", {clock_.now_ms()});
	});
}

Opened Book::connect(const App& app, const Pass& pass, const std::string& page) {
	const auto session = secret(kSessionPrefix);
	const auto now = clock_.now_ms();
	const auto id = clock_.id("fc_");
	auto row = store_.write([&](org::Tx& tx) {
		const auto held = tx.query("SELECT id FROM front_connections WHERE app_id = ? AND user_id = ? AND ended_at IS NULL ORDER BY last_seen_at DESC, connected_at DESC", {app.id, pass.user});
		for (std::size_t i = kPerScreen - 1; i < held.size(); ++i) tx.exec("UPDATE front_connections SET ended_at = ?, end_reason = 'replaced' WHERE id = ?", {now, held[i].at("id")});
		tx.exec("INSERT INTO front_connections (id, app_id, user_id, pass_id, session_sha256, page, connected_at, last_seen_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)", {id, app.id, pass.user, pass.id, digest(session), page, now, now});
		return *tx.first("SELECT * FROM front_connections WHERE id = ?", {id});
	});
	return {.connection = connection_of(row), .session = session};
}

std::optional<Connection> Book::find(std::string_view session, const std::string& pass) {
	if (!looks_secret(session, kSessionPrefix)) return std::nullopt;
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM front_connections WHERE session_sha256 = ? AND pass_id = ? AND ended_at IS NULL", {digest(session), pass}); });
	if (!row || clock_.now_ms() - number(*row, "last_seen_at") > kIdleMs) return std::nullopt;
	auto out = connection_of(*row);
	if (clock_.now_ms() - out.last_seen_at >= kSeenEveryMs) touch(out.id);
	return out;
}

bool Book::connection_live(const std::string& id) {
	return store_.read([&](org::Tx& tx) { return tx.first("SELECT id FROM front_connections WHERE id = ? AND ended_at IS NULL", {id}); }).has_value();
}

void Book::touch(const std::string& id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE front_connections SET last_seen_at = ? WHERE id = ? AND ended_at IS NULL", {clock_.now_ms(), id}); });
}

bool Book::disconnect(const std::string& id, const std::string& reason, const std::string& by) {
	return store_.write([&](org::Tx& tx) { return tx.exec("UPDATE front_connections SET ended_at = ?, end_reason = ?, ended_by = ? WHERE id = ? AND ended_at IS NULL", {clock_.now_ms(), reason, by, id}); }) == 1;
}

std::vector<Connection> Book::connections() {
	std::vector<Connection> out;
	const auto since = clock_.now_ms() - kIdleMs;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM front_connections WHERE ended_at IS NULL AND last_seen_at >= ? ORDER BY connected_at DESC, id", {since}); })) out.push_back(connection_of(row));
	return out;
}

std::vector<Json> Book::ended(std::int64_t limit) {
	return store_.read([&](org::Tx& tx) { return tx.query("SELECT id, app_id, user_id, page, connected_at, last_seen_at, ended_at, end_reason, ended_by FROM front_connections WHERE ended_at IS NOT NULL ORDER BY ended_at DESC, id LIMIT ?", {limit}); });
}

Book::Act Book::begin_act(const Connection& who, const std::string& request_id, const std::string& operation, const std::string& input_sha256) {
	return store_.write([&](org::Tx& tx) -> Act {
		const auto held = tx.first("SELECT * FROM front_acts WHERE user_id = ? AND app_id = ? AND request_id = ?", {who.user, who.app, request_id});
		if (!held) {
			tx.exec("INSERT INTO front_acts (user_id, app_id, request_id, connection_id, operation, input_sha256, started_at) VALUES (?, ?, ?, ?, ?, ?, ?)", {who.user, who.app, request_id, who.id, operation, input_sha256, clock_.now_ms()});
			return {};
		}
		if (text(*held, "operation") != operation || text(*held, "input_sha256") != input_sha256) return {.state = Act::State::different, .answer = {}};
		if (held->at("status").is_null()) return {.state = Act::State::unknown, .answer = {}};
		return {.state = Act::State::done, .answer = {static_cast<int>(number(*held, "status")), lapilli::json::parse(text(*held, "answer"))}};
	});
}

void Book::finish_act(const Connection& who, const std::string& request_id, const Answer& answer) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE front_acts SET status = ?, answer = ? WHERE user_id = ? AND app_id = ? AND request_id = ?", {answer.status, lapilli::json::stringify(answer.body), who.user, who.app, request_id});
	});
}

std::expected<Draft, std::string> Book::add_draft(const Connection& who, const Json& body, std::int64_t problems) {
	const auto written = lapilli::json::stringify(body);
	return store_.write([&](org::Tx& tx) -> std::expected<Draft, std::string> {
		const auto hash = digest(written);
		//同じ中身がもう待っていれば、増やさない
		if (const auto same = tx.first("SELECT * FROM front_drafts WHERE user_id = ? AND app_id = ? AND digest = ? AND state = 'open'", {who.user, who.app, hash})) return draft_of(*same);
		if (static_cast<std::int64_t>(tx.query("SELECT id FROM front_drafts WHERE user_id = ? AND state = 'open'", {who.user}).size()) >= kMaxOpenDrafts) return std::unexpected("too_many_drafts");
		const auto id = clock_.id("fd_");
		tx.exec("INSERT INTO front_drafts (id, app_id, user_id, body, digest, state, problems, created_at) VALUES (?, ?, ?, ?, ?, 'open', ?, ?)", {id, who.app, who.user, written, hash, problems, clock_.now_ms()});
		return draft_of(*tx.first("SELECT * FROM front_drafts WHERE id = ?", {id}));
	});
}

std::optional<Draft> Book::draft(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM front_drafts WHERE id = ?", {id}); });
	return row ? std::optional(draft_of(*row)) : std::nullopt;
}

std::vector<Draft> Book::drafts(const std::optional<std::string>& user) {
	std::vector<Draft> out;
	const auto rows = store_.read([&](org::Tx& tx) {
		const std::string tail = " ORDER BY created_at DESC, id LIMIT 100";
		return user ? tx.query("SELECT * FROM front_drafts WHERE user_id = ?" + tail, {*user}) : tx.query("SELECT * FROM front_drafts" + tail);
	});
	for (const auto& row : rows) out.push_back(draft_of(row));
	return out;
}

bool Book::close_draft(const std::string& id, const std::string& state, const std::string& by, const std::string& uid, std::int64_t rev) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE front_drafts SET state = ?, decided_by = ?, decided_at = ?, uid = ?, rev = ? WHERE id = ? AND state = 'open'", {state, by, clock_.now_ms(), uid.empty() ? Json(nullptr) : Json(uid), rev == 0 ? Json(nullptr) : Json(rev), id});
	}) == 1;
}

void Book::sweep() {
	store_.write([&](org::Tx& tx) {
		const auto now = clock_.now_ms();
		tx.exec("UPDATE front_connections SET ended_at = ?, end_reason = 'idle' WHERE ended_at IS NULL AND last_seen_at < ?", {now, now - kIdleMs});
		end_passes(tx, "expires_at <= ?", {now}, "expired", "");
		tx.exec("DELETE FROM front_connections WHERE ended_at < ?", {now - kKeepMs});
		tx.exec("DELETE FROM front_used_refresh WHERE pass_id IN (SELECT id FROM front_passes WHERE ended_at < ?)", {now - kKeepMs});
		tx.exec("DELETE FROM front_passes WHERE ended_at < ?", {now - kKeepMs});
		tx.exec("DELETE FROM front_acts WHERE started_at < ?", {now - kKeepMs});
		tx.exec("DELETE FROM front_apps WHERE state = 'stopped' AND decided_at < ?", {now - kKeepMs});
		return tx.exec("DELETE FROM front_drafts WHERE state <> 'open' AND decided_at < ?", {now - kKeepMs});
	});
}

} // namespace concordia::custom_frontend
