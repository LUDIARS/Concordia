// Domain: auto-loop
// @spec オートループの状態 (C++ 版)
#include "auto_loop/store.hpp"

#include "auto_loop/business_day.hpp"

#include <algorithm>
#include <utility>

namespace concordia::auto_loop {

using org::Json;

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr const char* kHeld = "held";
constexpr const char* kUnknown = "unknown";
constexpr const char* kReleased = "released";
constexpr const char* kOpen = "('held','unknown')";

std::string text(const Json& row, const char* column) { return org::text_of(row, column).value_or(""); }
std::int64_t number(const Json& row, const char* column) { return row.at(column).get<std::int64_t>(); }

Claim claim_from(const Json& row) {
	return {text(row, "reference"), text(row, "project"), text(row, "task_version"), text(row, "site_id"), text(row, "claim_id"), org::text_of(row, "card_id"), text(row, "state"),
		number(row, "claimed_at"), number(row, "updated_at")};
}

std::optional<Claim> find_claim(org::Tx& tx, const std::string& site_id, const std::string& claim_id) {
	const auto row = tx.first("SELECT * FROM nexus_loop_claims WHERE site_id=? AND claim_id=?", {site_id, claim_id});
	return row ? std::optional(claim_from(*row)) : std::nullopt;
}

bool is_open(const Claim& claim) { return claim.state == kHeld || claim.state == kUnknown; }

//その拠点のループが、いま動いていると名乗っているか
bool is_running(org::Tx& tx, const std::string& site_id, std::int64_t now) {
	const auto row = tx.first("SELECT running, received_at FROM nexus_loop_sites WHERE site_id=?", {site_id});
	return row && number(*row, "running") == 1 && now - number(*row, "received_at") <= kSilentAfterMs;
}

//Cc のほかの機能が受け持っている作業か。Nexus からは見えない
bool taken_by_concordia(org::Tx& tx, const std::string& reference) {
	struct Source {
		const char* table;
		const char* where;
	};
	static constexpr Source kSources[] = {
		{"desk_requests", "task_reference=?"},
		{"launch_proposals", "task_reference=? AND state IN ('pending','site_pending','approved','launched')"},
		{"knowledge_flow_jobs", "task_ref=?"},
		{"taskflow_task_state", "task_path=? AND (source_session IS NOT NULL OR delegation_run_id IS NOT NULL)"},
	};
	return std::any_of(std::begin(kSources), std::end(kSources), [&](const Source& source) {
		return tx.has_table(source.table) && tx.first(std::string("SELECT 1 AS n FROM ") + source.table + " WHERE " + source.where, {reference}).has_value();
	});
}

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	ensure_schema(db);
	return db;
}

} // namespace

std::string_view name_of(Refusal value) {
	switch (value) {
	case Refusal::None: return "none";
	case Refusal::LoopNotRunning: return "loop_not_running";
	case Refusal::Held: return "held";
	case Refusal::ResultUnknown: return "result_unknown";
	case Refusal::AlreadyFinished: return "already_finished";
	case Refusal::HeldByConcordia: return "held_by_concordia";
	case Refusal::ApprovalUsed: return "approval_used";
	case Refusal::ClaimIdReused: return "claim_id_reused";
	}
	return "held";
}

void ensure_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "nexus_loop_sites", "CREATE TABLE nexus_loop_sites (site_id TEXT PRIMARY KEY, running INTEGER NOT NULL, body TEXT NOT NULL, received_at INTEGER NOT NULL)");
	org::ensure_table(db, "nexus_loop_claims",
		"CREATE TABLE nexus_loop_claims (reference TEXT PRIMARY KEY, project TEXT NOT NULL, task_version TEXT NOT NULL, site_id TEXT NOT NULL, claim_id TEXT NOT NULL, card_id TEXT, "
		"state TEXT NOT NULL CHECK (state IN ('held','unknown','released','completed','already_done','failed','timed_out','returned')), "
		"claimed_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, UNIQUE (site_id, claim_id));"
		"CREATE INDEX idx_nexus_loop_claims_state ON nexus_loop_claims(state, claimed_at)");
	org::ensure_table(db, "nexus_loop_events", "CREATE TABLE nexus_loop_events (date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, kind TEXT NOT NULL, PRIMARY KEY (date, reference, kind))");
	org::ensure_table(db, "nexus_loop_days", "CREATE TABLE nexus_loop_days (date TEXT PRIMARY KEY)");
	org::ensure_table(db, "nexus_loop_deliveries", "CREATE TABLE nexus_loop_deliveries (key TEXT PRIMARY KEY, channel_id TEXT NOT NULL, started_at INTEGER NOT NULL, message_id TEXT)");
}

Store::Store(lapilli::sqlite::Database db, org::Clock clock)
	: store_(with_schema(std::move(db)), {"n", "running", "received_at", "claimed_at", "updated_at", "started_at"}), clock_(std::move(clock)) {}

void Store::event(org::Tx& tx, const std::string& project, const std::string& reference, std::string_view kind) const {
	tx.exec("INSERT INTO nexus_loop_events (date, project, reference, kind) VALUES (?,?,?,?) ON CONFLICT DO NOTHING", {business_date(clock_.now_ms()), project, reference, std::string(kind)});
}

void Store::mark(org::Tx& tx, const Claim& claim, std::string_view state) const {
	tx.exec("UPDATE nexus_loop_claims SET state=?, updated_at=? WHERE reference=?", {std::string(state), clock_.now_ms(), claim.reference});
	event(tx, claim.project, claim.reference, state);
}

// ---- 状況 ----

std::vector<std::string> Store::put_report(const std::string& site_id, std::string_view body, const LoopReport& report) {
	return store_.write([&](org::Tx& tx) {
		const auto now = clock_.now_ms();
		tx.exec("INSERT INTO nexus_loop_sites (site_id, running, body, received_at) VALUES (?,?,?,?) "
				"ON CONFLICT(site_id) DO UPDATE SET running=excluded.running, body=excluded.body, received_at=excluded.received_at",
			{site_id, report.running ? 1 : 0, std::string(body), now});
		//動いていた日は、作業が 0 件でも日報を出す
		if (report.running) tx.exec("INSERT INTO nexus_loop_days (date) VALUES (?) ON CONFLICT DO NOTHING", {business_date(now)});
		std::vector<std::string> not_held;
		for (const auto& id : report.claims) {
			const auto claim = find_claim(tx, site_id, id);
			if (!claim || !is_open(*claim)) not_held.push_back(id);
			//見失っていた作業を、その拠点がまだ持っていた
			else if (claim->state == kUnknown) tx.exec("UPDATE nexus_loop_claims SET state='held', updated_at=? WHERE reference=?", {now, claim->reference});
		}
		//一覧に無いのに持っているはずの作業は、その拠点が見失っている。終わったかは分からない
		for (const auto& row : tx.query("SELECT * FROM nexus_loop_claims WHERE site_id=? AND state='held'", {site_id})) {
			const auto claim = claim_from(row);
			if (std::find(report.claims.begin(), report.claims.end(), claim.claim_id) == report.claims.end()) mark(tx, claim, kUnknown);
		}
		return not_held;
	});
}

std::vector<SiteLoop> Store::sites() {
	std::vector<SiteLoop> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query("SELECT site_id, body, received_at FROM nexus_loop_sites ORDER BY site_id"); })) {
		//前の版が残した、今は読めない形の状況は、無いのと同じに扱う (次の報告で置き換わる)
		if (auto parsed = parse_loop_report(text(row, "body")); parsed.value) out.push_back({text(row, "site_id"), std::move(*parsed.value), number(row, "received_at")});
	}
	return out;
}

// ---- 作業を取る ----

Refusal Store::claim(const std::string& site_id, const ClaimRequest& request) {
	return store_.write([&](org::Tx& tx) {
		const auto now = clock_.now_ms();
		if (const auto same = find_claim(tx, site_id, request.claim_id)) {
			if (same->reference != request.reference || same->task_version != request.task_version) return Refusal::ClaimIdReused;
			//応答を受け取れずに送り直した届け出
			if (is_open(*same)) return same->state == kHeld ? Refusal::None : Refusal::ResultUnknown;
			return Refusal::AlreadyFinished;
		}
		if (!is_running(tx, site_id, now)) return Refusal::LoopNotRunning;
		if (const auto row = tx.first("SELECT * FROM nexus_loop_claims WHERE reference=?", {request.reference})) {
			const auto last = claim_from(*row);
			if (last.state == kHeld) return Refusal::Held;
			if (last.state == kUnknown) return Refusal::ResultUnknown;
			const bool done = last.state == name_of(Outcome::Completed) || last.state == name_of(Outcome::AlreadyDone);
			if (done && last.task_version == request.task_version) return Refusal::AlreadyFinished;
		}
		if (taken_by_concordia(tx, request.reference)) return Refusal::HeldByConcordia;
		//承認が効くのは 1 度渡すことだけ。始めずに返した作業の承認は、まだ使っていない
		if (request.card_id && tx.first("SELECT 1 AS n FROM nexus_loop_claims WHERE site_id=? AND card_id=? AND state<>'returned'", {site_id, *request.card_id})) return Refusal::ApprovalUsed;
		tx.exec("INSERT INTO nexus_loop_claims (reference, project, task_version, site_id, claim_id, card_id, state, claimed_at, updated_at) VALUES (?,?,?,?,?,?,'held',?,?) "
				"ON CONFLICT(reference) DO UPDATE SET project=excluded.project, task_version=excluded.task_version, site_id=excluded.site_id, claim_id=excluded.claim_id, card_id=excluded.card_id, "
				"state=excluded.state, claimed_at=excluded.claimed_at, updated_at=excluded.updated_at",
			{request.reference, request.project, request.task_version, site_id, request.claim_id, org::or_null(request.card_id), now, now});
		event(tx, request.project, request.reference, "claimed");
		return Refusal::None;
	});
}

Store::Finished Store::finish(const std::string& site_id, const std::vector<ClaimResult>& results) {
	return store_.write([&](org::Tx& tx) {
		Finished out;
		for (const auto& result : results) {
			const auto claim = find_claim(tx, site_id, result.claim_id);
			const auto outcome = name_of(result.outcome);
			//同じ結果の送り直しは、記録済みと答える
			if (claim && claim->state == outcome) {
				++out.recorded;
				continue;
			}
			if (!claim || !is_open(*claim)) {
				out.not_held.push_back(result.claim_id);
				continue;
			}
			mark(tx, *claim, outcome);
			++out.recorded;
		}
		return out;
	});
}

std::vector<Claim> Store::open_claims() {
	std::vector<Claim> out;
	for (const auto& row : store_.read([](org::Tx& tx) { return tx.query(std::string("SELECT * FROM nexus_loop_claims WHERE state IN ") + kOpen + " ORDER BY claimed_at, reference"); })) out.push_back(claim_from(row));
	return out;
}

Store::Release Store::release(const std::string& site_id, const std::string& claim_id) {
	return store_.write([&](org::Tx& tx) {
		const auto claim = find_claim(tx, site_id, claim_id);
		if (!claim || !is_open(*claim)) return Release::NotFound;
		if (claim->state == kHeld) {
			const auto site = tx.first("SELECT received_at FROM nexus_loop_sites WHERE site_id=?", {site_id});
			if (site && clock_.now_ms() - number(*site, "received_at") <= kSilentAfterMs) return Release::StillHeld;
		}
		mark(tx, *claim, kReleased);
		return Release::Released;
	});
}

void Store::forget(const std::string& site_id) {
	store_.write([&](org::Tx& tx) {
		for (const auto& row : tx.query("SELECT * FROM nexus_loop_claims WHERE site_id=? AND state='held'", {site_id})) mark(tx, claim_from(row), kUnknown);
		return tx.exec("DELETE FROM nexus_loop_sites WHERE site_id=?", {site_id});
	});
}

std::int64_t Store::sweep() {
	return store_.write([&](org::Tx& tx) {
		const auto oldest = clock_.now_ms() - kKeepDays * kDayMs;
		const auto removed = tx.exec(std::string("DELETE FROM nexus_loop_claims WHERE updated_at < ? AND state NOT IN ") + kOpen, {oldest});
		return removed + tx.exec("DELETE FROM nexus_loop_events WHERE date < ?", {business_date(oldest)});
	});
}

// ---- 日報 ----

std::vector<std::string> Store::report_dates(const std::string& before) {
	std::vector<std::string> out;
	for (const auto& row : store_.read([&](org::Tx& tx) {
			 return tx.query("SELECT date FROM (SELECT date FROM nexus_loop_events UNION SELECT date FROM nexus_loop_days) LEFT JOIN nexus_loop_deliveries ON key='day:' || date "
							 "WHERE date < ? AND message_id IS NULL ORDER BY date",
				 {before});
		 })) out.push_back(text(row, "date"));
	return out;
}

Store::DayCounts Store::day(const std::string& date) {
	DayCounts out;
	for (const auto& row : store_.read([&](org::Tx& tx) { return tx.query("SELECT project, kind, count(*) AS n FROM nexus_loop_events WHERE date=? GROUP BY project, kind", {date}); })) {
		out[text(row, "project")][text(row, "kind")] = number(row, "n");
	}
	return out;
}

std::optional<Delivery> Store::delivery(const std::string& key) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT channel_id,started_at,message_id FROM nexus_loop_deliveries WHERE key=?", {key}); });
	if (!row) return std::nullopt;
	return Delivery{text(*row, "channel_id"), number(*row, "started_at"), org::text_of(*row, "message_id")};
}

bool Store::reserve_delivery(const std::string& key, const std::string& channel_id) {
	return store_.write([&](org::Tx& tx) { return tx.exec("INSERT INTO nexus_loop_deliveries (key,channel_id,started_at) VALUES (?,?,?) ON CONFLICT DO NOTHING", {key, channel_id, clock_.now_ms()}); }) == 1;
}

bool Store::retry_delivery(const std::string& key, std::int64_t previous_start) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE nexus_loop_deliveries SET started_at=? WHERE key=? AND started_at=? AND message_id IS NULL", {clock_.now_ms(), key, previous_start});
	}) == 1;
}

void Store::delivered(const std::string& key, const std::string& message_id) {
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE nexus_loop_deliveries SET message_id=? WHERE key=? AND message_id IS NULL", {message_id, key}); });
}

} // namespace concordia::auto_loop
