#include "unity_hub/store.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

namespace concordia::unity_hub {

namespace {

using org::or_null;
using org::text_of;

constexpr std::int64_t kStaleClaimMs = 10 * 60 * 1000;
//台帳より前に TS 版が使っていた版。これより大きいファイルは知らない形
constexpr std::int64_t kLegacyUserVersion = 1;

constexpr const char* kSchema = R"(
CREATE TABLE IF NOT EXISTS glab_unity_tokens (id TEXT PRIMARY KEY, token_hash TEXT NOT NULL UNIQUE, display_prefix TEXT NOT NULL,
	discord_user_id TEXT NOT NULL, guild_id TEXT NOT NULL, label TEXT, created_at TEXT NOT NULL, expires_at TEXT NOT NULL, last_used_at TEXT, revoked_at TEXT);
CREATE INDEX IF NOT EXISTS glab_unity_tokens_user ON glab_unity_tokens(discord_user_id);
CREATE INDEX IF NOT EXISTS glab_unity_tokens_revoked ON glab_unity_tokens(revoked_at);
CREATE TABLE IF NOT EXISTS glab_unity_audit (id INTEGER PRIMARY KEY AUTOINCREMENT, at TEXT NOT NULL, kind TEXT NOT NULL, token_id TEXT,
	discord_user_id TEXT, country TEXT, ip TEXT, operation TEXT NOT NULL, result TEXT NOT NULL, detail TEXT);
CREATE INDEX IF NOT EXISTS glab_unity_audit_at ON glab_unity_audit(at);
CREATE TABLE IF NOT EXISTS glab_unity_calliope (project TEXT PRIMARY KEY, payload TEXT NOT NULL, generated_at TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS glab_unity_spec_jobs (id INTEGER PRIMARY KEY AUTOINCREMENT, repo TEXT NOT NULL, pr_number INTEGER NOT NULL,
	head_sha TEXT NOT NULL, pr_url TEXT NOT NULL, title TEXT NOT NULL, draft INTEGER NOT NULL DEFAULT 0, enqueued_at TEXT NOT NULL, claimed_at TEXT,
	done_at TEXT, error TEXT, UNIQUE(repo, pr_number, head_sha));
CREATE TABLE IF NOT EXISTS glab_unity_spec_drafts (id TEXT PRIMARY KEY, project TEXT NOT NULL, repo TEXT NOT NULL, pr_number INTEGER NOT NULL,
	pr_url TEXT NOT NULL, head_sha TEXT NOT NULL, title TEXT NOT NULL, praeforma_project_id TEXT NOT NULL, fragment_id TEXT, reconstruction_id TEXT,
	status TEXT NOT NULL, body TEXT NOT NULL, reviewed_by TEXT, review_comment TEXT, created_at TEXT NOT NULL, updated_at TEXT NOT NULL,
	UNIQUE(repo, pr_number, head_sha));
CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_project ON glab_unity_spec_drafts(project, updated_at);
CREATE INDEX IF NOT EXISTS glab_unity_tokens_expires ON glab_unity_tokens(expires_at);
CREATE INDEX IF NOT EXISTS glab_unity_spec_jobs_done ON glab_unity_spec_jobs(done_at);
CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_updated ON glab_unity_spec_drafts(updated_at);
CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_reviewer ON glab_unity_spec_drafts(reviewed_by);
CREATE INDEX IF NOT EXISTS glab_unity_audit_user ON glab_unity_audit(discord_user_id);
)";

const std::vector<std::string> kIntegers = {"id", "pr_number", "draft", "user_version"};
constexpr const char* kErasedUser = "redacted";

void ensure_schema(lapilli::sqlite::Database& db) {
	std::int64_t version = 0;
	db.prepare("PRAGMA user_version").for_each([&](const lapilli::sqlite::Statement& row) { version = row.column_int64(0); });
	if (version > kLegacyUserVersion) throw std::runtime_error("glab_unity_hub_schema_unknown (user_version " + std::to_string(version) + ")");
	lapilli::sqlite::Transaction tx(db);
	db.exec(kSchema);
	tx.commit();
}

std::string text(const Json& row, const char* column) { return text_of(row, column).value_or(""); }

Token token_of(const Json& row) {
	return {text(row, "id"), text(row, "token_hash"), text(row, "display_prefix"), text(row, "discord_user_id"), text(row, "guild_id"), text_of(row, "label"),
		text(row, "created_at"), text(row, "expires_at"), text_of(row, "last_used_at"), text_of(row, "revoked_at")};
}

PullRequest pull_request_of(const Json& row) {
	return {text(row, "repo"), row.at("pr_number").get<std::int64_t>(), text(row, "head_sha"), text(row, "title"), text(row, "pr_url"),
		row.value("draft", std::int64_t{0}) == 1};
}

SpecDraft draft_of(const Json& row) {
	return {text(row, "id"), text(row, "project"), pull_request_of(row), text(row, "praeforma_project_id"), text_of(row, "fragment_id"),
		text_of(row, "reconstruction_id"), text(row, "status"), text(row, "body"), text_of(row, "reviewed_by"), text(row, "created_at"), text(row, "updated_at")};
}

std::vector<std::string> ids_of(const std::vector<Json>& rows) {
	std::vector<std::string> out;
	for (const auto& row : rows) out.push_back(text(row, "id"));
	return out;
}

std::string clipped(const std::string& value, long long size) { return lapilli::text::js_slice(value, 0, size); }

} // namespace

HubStore::HubStore(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms, std::function<void(const std::string&)> warn)
	: store_((ensure_schema(db), std::move(db))), now_ms_(std::move(now_ms)), warn_(std::move(warn)) {}

std::unique_ptr<HubStore> HubStore::open(const std::filesystem::path& path, bool create, std::function<std::int64_t()> now_ms,
	std::function<void(const std::string&)> warn) {
	std::error_code ignored;
	if (!create && !std::filesystem::exists(path, ignored)) return nullptr;
	lapilli::sqlite::OpenOptions options;
	options.create = create;
	options.wal = true;
	const auto utf8 = path.u8string();
	return std::make_unique<HubStore>(lapilli::sqlite::Database::open(std::string(utf8.begin(), utf8.end()), options), std::move(now_ms), std::move(warn));
}

std::string HubStore::now() const { return shared::format_iso_ms(now_ms_()); }

void HubStore::insert_token(const Token& t) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO glab_unity_tokens (id, token_hash, display_prefix, discord_user_id, guild_id, label, created_at, expires_at, last_used_at, revoked_at) "
					   "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
			{t.id, t.hash, t.display_prefix, t.user_id, t.guild_id, or_null(t.label), t.created_at, t.expires_at, or_null(t.last_used_at), or_null(t.revoked_at)});
	});
}

std::optional<Token> HubStore::find_token(const std::string& hash) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM glab_unity_tokens WHERE token_hash = ?", {hash}); });
	return row ? std::optional(token_of(*row)) : std::nullopt;
}

std::vector<Token> HubStore::tokens_of(const std::string& user_id) {
	std::vector<Token> out;
	const auto rows = store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM glab_unity_tokens WHERE discord_user_id = ? ORDER BY created_at", {user_id}); });
	for (const auto& row : rows) out.push_back(token_of(row));
	return out;
}

void HubStore::revoke_token(const std::string& id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE glab_unity_tokens SET revoked_at = ? WHERE id = ? AND revoked_at IS NULL", {now(), id}); });
}

void HubStore::touch_token(const std::string& id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE glab_unity_tokens SET last_used_at = ? WHERE id = ?", {now(), id}); });
}

std::vector<std::string> HubStore::revoked_between(std::int64_t since_ms) {
	return ids_of(store_.read([&](org::Tx& tx) {
		return tx.query("SELECT id FROM glab_unity_tokens WHERE revoked_at IS NOT NULL AND revoked_at >= ?", {shared::format_iso_ms(since_ms)});
	}));
}

std::vector<std::string> HubStore::expired_between(std::int64_t since_ms, std::int64_t until_ms) {
	return ids_of(store_.read([&](org::Tx& tx) {
		return tx.query("SELECT id FROM glab_unity_tokens WHERE expires_at > ? AND expires_at <= ?", {shared::format_iso_ms(since_ms), shared::format_iso_ms(until_ms)});
	}));
}

void HubStore::record(const AuditEntry& e) {
	try {
		store_.write([&](org::Tx& tx) {
			return tx.exec("INSERT INTO glab_unity_audit (at, kind, token_id, discord_user_id, country, ip, operation, result, detail) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
				{now(), e.kind, or_null(e.token_id), or_null(e.user_id), or_null(e.country), or_null(e.ip), clipped(e.operation, 120), clipped(e.result, 120),
					e.detail ? Json(clipped(*e.detail, 500)) : Json(nullptr)});
		});
	} catch (const std::exception&) {
		if (warn_) warn_("glab unity audit write failed");
	}
}

std::optional<Json> HubStore::calliope_product(const std::string& project) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT payload FROM glab_unity_calliope WHERE project = ?", {project}); });
	return row ? lapilli::json::try_parse(text(*row, "payload")) : std::nullopt;
}

bool HubStore::enqueue_job(const PullRequest& pr) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO glab_unity_spec_jobs (repo, pr_number, head_sha, pr_url, title, draft, enqueued_at) VALUES (?, ?, ?, ?, ?, ?, ?) ON CONFLICT DO NOTHING",
			{pr.repo, pr.number, pr.head_sha, pr.url, pr.title, pr.draft ? 1 : 0, now()}) > 0;
	});
}

std::optional<SpecJob> HubStore::claim_job() {
	return store_.write([&](org::Tx& tx) -> std::optional<SpecJob> {
		const auto row = tx.first("SELECT * FROM glab_unity_spec_jobs WHERE done_at IS NULL AND (claimed_at IS NULL OR claimed_at < ?) ORDER BY id LIMIT 1",
			{shared::format_iso_ms(now_ms_() - kStaleClaimMs)}, kIntegers);
		if (!row) return std::nullopt;
		const auto id = row->at("id").get<std::int64_t>();
		tx.exec("UPDATE glab_unity_spec_jobs SET claimed_at = ? WHERE id = ?", {now(), id});
		return SpecJob{id, pull_request_of(*row)};
	});
}

void HubStore::finish_job(std::int64_t id, const std::optional<std::string>& error) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE glab_unity_spec_jobs SET done_at = ?, error = ? WHERE id = ?", {now(), or_null(error), id}); });
}

void HubStore::save_draft(const SpecDraft& d) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("INSERT INTO glab_unity_spec_drafts (id, project, repo, pr_number, pr_url, head_sha, title, praeforma_project_id, fragment_id, reconstruction_id, "
					   "status, body, reviewed_by, review_comment, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, ?, ?) ON CONFLICT DO NOTHING",
			{d.id, d.project, d.pr.repo, d.pr.number, d.pr.url, d.pr.head_sha, d.pr.title, d.praeforma_project_id, or_null(d.fragment_id), or_null(d.reconstruction_id),
				d.status, d.body, or_null(d.reviewed_by), d.created_at, d.updated_at});
	});
}

std::vector<SpecDraft> HubStore::drafts_of(const std::string& project) {
	std::vector<SpecDraft> out;
	const auto rows = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM glab_unity_spec_drafts WHERE project = ? ORDER BY updated_at DESC LIMIT 200", {project}, {"pr_number"});
	});
	for (const auto& row : rows) out.push_back(draft_of(row));
	return out;
}

std::optional<SpecDraft> HubStore::draft(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM glab_unity_spec_drafts WHERE id = ?", {id}, {"pr_number"}); });
	return row ? std::optional(draft_of(*row)) : std::nullopt;
}

void HubStore::set_draft_status(const std::string& id, const std::string& status) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE glab_unity_spec_drafts SET status = ?, updated_at = ? WHERE id = ?", {status, now(), id}); });
}

void HubStore::review_draft(const std::string& id, const std::string& status, const std::string& reviewer, const std::optional<std::string>& comment,
	const std::string& reconstruction_id) {
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE glab_unity_spec_drafts SET status = ?, reviewed_by = ?, review_comment = ?, reconstruction_id = ?, updated_at = ? WHERE id = ?",
			{status, reviewer, or_null(comment), reconstruction_id, now(), id});
	});
}

const std::vector<HubStore::CleanupStep>& HubStore::cleanup_steps() {
	static const std::vector<CleanupStep> steps = {
		{"glab-draft-bodies", 90,
			"UPDATE glab_unity_spec_drafts SET body = '' WHERE id IN (SELECT id FROM glab_unity_spec_drafts WHERE status <> 'draft' AND body <> '' AND updated_at < ?1 LIMIT ?2)"},
		{"glab-review-comments", 30,
			"UPDATE glab_unity_spec_drafts SET review_comment = NULL WHERE id IN (SELECT id FROM glab_unity_spec_drafts WHERE review_comment IS NOT NULL AND updated_at < ?1 LIMIT ?2)"},
		{"glab-reviewers", 180,
			"UPDATE glab_unity_spec_drafts SET reviewed_by = NULL WHERE id IN (SELECT id FROM glab_unity_spec_drafts WHERE reviewed_by IS NOT NULL AND updated_at < ?1 LIMIT ?2)"},
		{"glab-drafts", 365, "DELETE FROM glab_unity_spec_drafts WHERE id IN (SELECT id FROM glab_unity_spec_drafts WHERE updated_at < ?1 LIMIT ?2)"},
		{"glab-tokens", 180,
			"DELETE FROM glab_unity_tokens WHERE id IN (SELECT id FROM glab_unity_tokens WHERE (revoked_at IS NOT NULL AND revoked_at < ?1) OR expires_at < ?1 LIMIT ?2)"},
		{"glab-audit-network", 30,
			"UPDATE glab_unity_audit SET ip = NULL, country = NULL WHERE id IN (SELECT id FROM glab_unity_audit WHERE (ip IS NOT NULL OR country IS NOT NULL) AND at < ?1 LIMIT ?2)"},
		{"glab-audit", 180, "DELETE FROM glab_unity_audit WHERE id IN (SELECT id FROM glab_unity_audit WHERE at < ?1 LIMIT ?2)"},
		{"glab-jobs", 30, "DELETE FROM glab_unity_spec_jobs WHERE id IN (SELECT id FROM glab_unity_spec_jobs WHERE done_at IS NOT NULL AND done_at < ?1 LIMIT ?2)"},
	};
	return steps;
}

std::int64_t HubStore::clean(const CleanupStep& step, std::int64_t cutoff_ms, std::int64_t limit) {
	return store_.write([&](org::Tx& tx) { return tx.exec(step.sql, {shared::format_iso_ms(cutoff_ms), limit}); });
}

Json HubStore::export_person(const std::string& user_id) {
	return store_.read([&](org::Tx& tx) {
		return Json{
			{"glab_unity_tokens", tx.query("SELECT display_prefix, label, guild_id, created_at, expires_at, last_used_at, revoked_at FROM glab_unity_tokens "
										   "WHERE discord_user_id = ? ORDER BY created_at", {user_id})},
			{"glab_unity_audit", tx.query("SELECT at, kind, country, ip, operation, result, detail FROM glab_unity_audit WHERE discord_user_id = ? ORDER BY id", {user_id})},
			{"glab_unity_spec_drafts", tx.query("SELECT id, project, repo, pr_number, status, review_comment, updated_at FROM glab_unity_spec_drafts "
												"WHERE reviewed_by = ? ORDER BY updated_at", {user_id}, {"pr_number"})},
		};
	});
}

Json HubStore::erase_person(const std::string& user_id) {
	return store_.write([&](org::Tx& tx) {
		Json out = Json::object();
		out["glab_unity_tokens"] = tx.exec("DELETE FROM glab_unity_tokens WHERE discord_user_id = ?", {user_id});
		out["glab_unity_audit"] =
			tx.exec("UPDATE glab_unity_audit SET discord_user_id = ?, ip = NULL, country = NULL, detail = NULL WHERE discord_user_id = ?", {kErasedUser, user_id});
		out["glab_unity_spec_drafts"] = tx.exec("UPDATE glab_unity_spec_drafts SET reviewed_by = NULL, review_comment = NULL WHERE reviewed_by = ?", {user_id});
		return out;
	});
}

} // namespace concordia::unity_hub
