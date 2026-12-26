// Domain: testing-traffic
// 試験の占有の台帳と宣言の開け閉め (P7f)。説明は claims.hpp。
#include "checkouts/claims.hpp"

#include "shared/text.hpp"

#include <algorithm>
#include <set>

namespace concordia::checkouts {

using lapilli::json::Json;

namespace {

//TS 版 src/db/schema.ts と同じ形 (移行の基準 41)
constexpr const char* kCreateClaims = R"SQL(CREATE TABLE IF NOT EXISTS service_test_claims (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    service     TEXT NOT NULL,
    session_id  TEXT NOT NULL,
    branch      TEXT,
    note        TEXT NOT NULL DEFAULT '',
    started_at  INTEGER NOT NULL,
    released_at INTEGER
  ))SQL";
constexpr const char* kIndexActive = R"SQL(CREATE INDEX IF NOT EXISTS idx_service_test_claims_active
     ON service_test_claims(service, released_at, started_at))SQL";
constexpr const char* kIndexSession = R"SQL(CREATE INDEX IF NOT EXISTS idx_service_test_claims_session
     ON service_test_claims(session_id, released_at))SQL";

const std::vector<std::string> kColumns = {"id", "service", "session_id", "branch", "note", "started_at", "released_at"};

constexpr const char* kSelect = "SELECT id, service, session_id, branch, note, started_at, released_at FROM service_test_claims";

TestClaim read_row(const lapilli::sqlite::Statement& s) {
	TestClaim claim;
	claim.id = s.column_int64(0);
	claim.service = s.column_text(1);
	claim.session_id = s.column_text(2);
	claim.branch = s.column_optional<std::string>(3);
	claim.note = s.column_optional<std::string>(4).value_or("");
	claim.started_at = s.column_int64(5);
	claim.released_at = s.column_optional<std::int64_t>(6);
	return claim;
}

void bind_json(lapilli::sqlite::Statement& statement, const std::vector<Json>& args) {
	int index = 0;
	for (const auto& value : args) {
		++index;
		if (value.is_null()) statement.bind_null(index);
		else if (value.is_number_integer()) statement.bind_int64(index, value.get<std::int64_t>());
		else statement.bind_text(index, value.get<std::string>());
	}
}

std::string holders_of(const std::vector<TestClaim>& claims) {
	std::string out;
	for (const auto& claim : claims) {
		if (!out.empty()) out += ", ";
		out += claim.session_id + " (" + (claim.note.empty() ? std::string("note なし") : claim.note) + ")";
	}
	return out;
}

} // namespace

Json claim_json(const TestClaim& claim) {
	Json out = Json::object();
	out["id"] = claim.id;
	out["service"] = claim.service;
	out["session_id"] = claim.session_id;
	out["branch"] = claim.branch ? Json(*claim.branch) : Json(nullptr);
	out["note"] = claim.note;
	out["started_at"] = claim.started_at;
	out["released_at"] = claim.released_at ? Json(*claim.released_at) : Json(nullptr);
	return out;
}

void ensure_claims_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	const auto columns = db.table_columns("service_test_claims");
	if (columns.empty()) {
		db.exec(kCreateClaims);
	} else {
		std::string missing;
		for (const auto& name : kColumns) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw ClaimsSchemaError("service_test_claims lacks columns: " + missing);
	}
	db.exec(kIndexActive);
	db.exec(kIndexSession);
	tx.commit();
}

std::optional<std::vector<TestClaim>> list_active_claims(lapilli::sqlite::Database& db, std::int64_t now_sec) {
	if (db.table_columns("service_test_claims").empty()) return std::nullopt;
	std::vector<TestClaim> out;
	auto statement = db.prepare(std::string(kSelect) + " WHERE released_at IS NULL AND started_at > ? ORDER BY started_at DESC");
	statement.bind_all(now_sec - kTestClaimTtlSec);
	statement.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(read_row(s)); });
	return out;
}

ClaimsRepository::ClaimsRepository(lapilli::sqlite::Database db) : db_(std::move(db)) {}

std::vector<TestClaim> ClaimsRepository::query_locked(const std::string& sql, const std::vector<Json>& args) {
	std::vector<TestClaim> out;
	auto statement = db_.prepare(sql);
	bind_json(statement, args);
	statement.for_each([&out](const lapilli::sqlite::Statement& s) { out.push_back(read_row(s)); });
	return out;
}

ClaimResult ClaimsRepository::claim(const std::string& service, const std::string& session_id, const std::optional<std::string>& branch,
	const std::string& note, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	const auto cutoff = now_sec - kTestClaimTtlSec;
	ClaimResult result;
	//上書きで閉じる自分の宣言のうち、生きていたもの (TS 版は宣言の前に listActive で拾う)
	result.replaced = query_locked(std::string(kSelect) + " WHERE released_at IS NULL AND started_at > ? AND session_id = ? AND service = ? ORDER BY started_at DESC",
		{Json(cutoff), Json(session_id), Json(service)});
	lapilli::sqlite::Transaction tx(db_);
	result.conflicts = query_locked(std::string(kSelect) + " WHERE service = ? AND session_id != ? AND released_at IS NULL AND started_at > ?",
		{Json(service), Json(session_id), Json(cutoff)});
	auto update = db_.prepare("UPDATE service_test_claims SET released_at = ? WHERE service = ? AND session_id = ? AND released_at IS NULL");
	update.bind_all(now_sec, service, session_id);
	update.run();
	auto insert = db_.prepare("INSERT INTO service_test_claims (service, session_id, branch, note, started_at) VALUES (?, ?, ?, ?, ?)");
	insert.bind_all(service, session_id, branch, note, now_sec);
	const auto inserted = insert.run();
	auto rows = query_locked(std::string(kSelect) + " WHERE id = ?", {Json(inserted.last_insert_rowid)});
	tx.commit();
	result.claim = rows.at(0);
	return result;
}

ClaimsRepository::ReleaseResult ClaimsRepository::release(const std::string& session_id, const std::optional<std::string>& service, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	ReleaseResult result;
	const auto cutoff = now_sec - kTestClaimTtlSec;
	lapilli::sqlite::Transaction tx(db_);
	if (service) {
		result.active = query_locked(std::string(kSelect) + " WHERE released_at IS NULL AND started_at > ? AND session_id = ? AND service = ? ORDER BY started_at DESC",
			{Json(cutoff), Json(session_id), Json(*service)});
		auto update = db_.prepare("UPDATE service_test_claims SET released_at = ? WHERE session_id = ? AND service = ? AND released_at IS NULL");
		update.bind_all(now_sec, session_id, *service);
		result.released = update.run().changes;
	} else {
		result.active = query_locked(std::string(kSelect) + " WHERE released_at IS NULL AND started_at > ? AND session_id = ? ORDER BY started_at DESC",
			{Json(cutoff), Json(session_id)});
		auto update = db_.prepare("UPDATE service_test_claims SET released_at = ? WHERE session_id = ? AND released_at IS NULL");
		update.bind_all(now_sec, session_id);
		result.released = update.run().changes;
	}
	tx.commit();
	return result;
}

std::optional<std::vector<TestClaim>> ClaimsRepository::list_active(std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	return list_active_claims(db_, now_sec);
}

std::vector<TestClaim> ClaimsRepository::list_unreleased() {
	const std::lock_guard lock(mutex_);
	return query_locked(std::string(kSelect) + " WHERE released_at IS NULL ORDER BY started_at DESC", {});
}

bool ClaimsRepository::has_active_claim(const std::string& session_id, std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	return !query_locked(std::string(kSelect) + " WHERE session_id = ? AND released_at IS NULL AND started_at > ? LIMIT 1",
		{Json(session_id), Json(now_sec - kTestClaimTtlSec)})
				.empty();
}

std::vector<TestClaim> ClaimsRepository::expire(std::int64_t now_sec) {
	const std::lock_guard lock(mutex_);
	const auto cutoff = now_sec - kTestClaimTtlSec;
	lapilli::sqlite::Transaction tx(db_);
	auto expired = query_locked(std::string(kSelect) + " WHERE released_at IS NULL AND started_at <= ? ORDER BY started_at ASC", {Json(cutoff)});
	if (!expired.empty()) {
		auto update = db_.prepare("UPDATE service_test_claims SET released_at = ? WHERE released_at IS NULL AND started_at <= ?");
		update.bind_all(now_sec, cutoff);
		update.run();
		for (auto& claim : expired) claim.released_at = now_sec;
	}
	tx.commit();
	return expired;
}

std::string conflict_text_for_claimer(const std::string& service, const std::vector<TestClaim>& conflicts) {
	return "⚠️ テスト交通整備: サービス「" + service + "」は現在 " + holders_of(conflicts) + " もテスト中です。競合しないよう調整してください。";
}

std::string conflict_text_for_holder(const std::string& service, const std::string& claimer, const std::string& note) {
	return "⚠️ テスト交通整備: サービス「" + service + "」のテストを " + claimer + " も開始しました (" + (note.empty() ? std::string("note なし") : note) +
		")。競合しないよう調整してください。";
}

std::vector<control_cards::CardSourceItem> testing_conflict_cards(const std::vector<TestClaim>& active) {
	std::map<std::string, std::vector<const TestClaim*>> by_service;
	for (const auto& claim : active) by_service[claim.service].push_back(&claim);
	std::vector<control_cards::CardSourceItem> out;
	for (const auto& [service, claims] : by_service) {
		std::set<std::string> claimants;
		for (const auto* claim : claims) claimants.insert(claim->session_id);
		if (claimants.size() < 2) continue;
		//古い順に並べる (先にテストしていた宣言から)
		std::vector<TestClaim> ordered;
		for (const auto* claim : claims) ordered.push_back(*claim);
		std::stable_sort(ordered.begin(), ordered.end(), [](const TestClaim& a, const TestClaim& b) { return a.started_at < b.started_at; });
		control_cards::CardSourceItem item;
		item.source_kind = kTestingConflictSource;
		item.source_key = std::string(kTestingConflictSource) + ":" + service;
		item.card_kind = control_cards::CardKind::human_action;
		item.summary = shared::clip_text("テスト交通整備: サービス「" + service + "」を " + std::to_string(claimants.size()) +
				" 件の宣言者が同時にテスト中です: " + holders_of(ordered),
			control_cards::kSummaryMaxChars);
		item.human_action = "競合しないようテストの順番を決め、終わった側は POST /v1/testing/release で解放する";
		item.raised_at = ordered.back().started_at * 1000;
		item.link = "/v1/testing";
		out.push_back(std::move(item));
	}
	return out;
}

} // namespace concordia::checkouts
