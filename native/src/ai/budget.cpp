// Domain: org-key-budget
#include "ai/budget.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>

namespace concordia::ai {
namespace {

constexpr std::int64_t kHourMs = 3'600'000;
constexpr const char* kCompanyTier = "company:hq";
constexpr std::array<const char*, 2> kVendors = {"anthropic", "openai"};
constexpr std::array<double, 2> kNoticeThresholds = {0.8, 1.0};

std::string org_tier(const std::string& vendor) { return "org:" + vendor; }

std::optional<std::int64_t> number(const Json& row, const std::string& column) {
	const auto& value = row.at(column);
	return value.is_null() ? std::nullopt : std::optional(value.get<std::int64_t>());
}
Json number_or_null(const std::optional<std::int64_t>& value) { return value ? Json(*value) : Json(nullptr); }

Limit limit_of(const Json& row, const std::string& prefix) { return {number(row, prefix + "_micro_usd"), number(row, prefix + "_turns")}; }
Json limit_json(const Limit& limit) { return Json{{"microUsd", number_or_null(limit.micro_usd)}, {"turns", number_or_null(limit.turns)}}; }

std::optional<Json> limits_row(org::Tx& tx, const std::string& tier) { return tx.first("SELECT * FROM org_budget_limits WHERE tier_key = ?", {tier}); }

std::optional<OrgLimits> org_limits(org::Tx& tx, const std::string& vendor) {
	const auto row = limits_row(tx, org_tier(vendor));
	if (!row) return std::nullopt;
	return OrgLimits{limit_of(*row, "day"), limit_of(*row, "month"), number(*row, "reserve_micro_usd").value_or(0)};
}
std::optional<SelfLimits> self_limits(org::Tx& tx) {
	const auto row = limits_row(tx, "self");
	return row ? std::optional(SelfLimits{limit_of(*row, "day"), limit_of(*row, "month")}) : std::nullopt;
}
//ほかの列 (会社と人の分) は、この段の行では使わない。TS 版と同じく空で書く
void write_limits(org::Tx& tx, const std::string& tier, const Limit& day, const Limit& month, const Json& reserve, std::int64_t now) {
	tx.exec("INSERT INTO org_budget_limits (tier_key, day_set, day_micro_usd, day_turns, month_set, month_micro_usd, month_turns, reserve_micro_usd, updated_at) "
			"VALUES (?, 1, ?, ?, 1, ?, ?, ?, ?) ON CONFLICT(tier_key) DO UPDATE SET day_set = 1, day_micro_usd = excluded.day_micro_usd, day_turns = excluded.day_turns, "
			"month_set = 1, month_micro_usd = excluded.month_micro_usd, month_turns = excluded.month_turns, reserve_micro_usd = excluded.reserve_micro_usd, updated_at = excluded.updated_at",
		{tier, number_or_null(day.micro_usd), number_or_null(day.turns), number_or_null(month.micro_usd), number_or_null(month.turns), reserve, now});
}

PeriodUsage period_usage(org::Tx& tx, const std::string& tier, const char* kind, const std::string& key) {
	const auto row = tx.first("SELECT * FROM org_budget_usage WHERE tier_key = ? AND period_kind = ? AND period_key = ?", {tier, kind, key});
	if (!row) return {};
	return {{*number(*row, "settled_micro_usd"), *number(*row, "settled_turns")}, {*number(*row, "reserved_micro_usd"), *number(*row, "reserved_turns")}};
}
Amount used(const PeriodUsage& usage) { return {usage.settled.micro_usd + usage.reserved.micro_usd, usage.settled.turns + usage.reserved.turns}; }

void add_usage(org::Tx& tx, const std::string& tier, const char* kind, const std::string& key, const Amount& settled, const Amount& reserved, std::int64_t now) {
	tx.exec("INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, updated_at) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(tier_key, period_kind, period_key) DO UPDATE SET "
			"settled_micro_usd = org_budget_usage.settled_micro_usd + excluded.settled_micro_usd, settled_turns = org_budget_usage.settled_turns + excluded.settled_turns, "
			"reserved_micro_usd = org_budget_usage.reserved_micro_usd + excluded.reserved_micro_usd, reserved_turns = org_budget_usage.reserved_turns + excluded.reserved_turns, "
			"updated_at = excluded.updated_at",
		{tier, kind, key, settled.micro_usd, settled.turns, reserved.micro_usd, reserved.turns, now});
}
//予約・台帳の行が数えられる升目の全部に足す。人の段の行 (TS 版の相談) はセッションの升目も持つ
void add_all(org::Tx& tx, const Json& row, const Amount& settled, const Amount& reserved, std::int64_t now) {
	const auto subject = row.at("subject_tier").get<std::string>();
	for (const char* column : {"org_tier", "company_tier", "subject_tier"}) {
		const auto tier = row.at(column).get<std::string>();
		if (tier == "redacted") continue;
		add_usage(tx, tier, "day", row.at("day_key").get<std::string>(), settled, reserved, now);
		add_usage(tx, tier, "month", row.at("month_key").get<std::string>(), settled, reserved, now);
	}
	if (subject.starts_with("person:") && row.at("session_id").is_string()) add_usage(tx, subject, "session", row.at("session_id").get<std::string>(), settled, reserved, now);
}

void refuse(org::Tx& tx, const std::string& reason, const Json& tier, const std::string& session, std::int64_t now) {
	tx.exec("INSERT INTO org_budget_refusals (bucket_start, reason, stage, tier_key, company_id, requester_hmac, session_id, count, first_at, last_at) "
			"VALUES (?, ?, 'call', ?, 'hq', '', ?, 1, ?, ?) ON CONFLICT(bucket_start, reason, stage, requester_hmac) DO UPDATE SET "
			"count = org_budget_refusals.count + 1, last_at = excluded.last_at, tier_key = excluded.tier_key, session_id = excluded.session_id",
		{now / kHourMs * kHourMs, reason, tier, session, now, now});
}

//予約を台帳の 1 行に置き換え、集計を予約から精算済みへ移す
void finalize(org::Tx& tx, const Json& row, std::int64_t now, const std::string& model, const std::optional<Usage>& usage, std::optional<std::int64_t> actual) {
	const Amount reserved{*number(row, "micro_usd"), *number(row, "turns")};
	const Amount settled{actual.value_or(reserved.micro_usd), reserved.turns};
	const auto spent = usage.value_or(Usage{});
	tx.exec("INSERT INTO org_budget_ledger (id, at, reserved_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier, day_key, month_key, input_tokens, "
			"cache_read_tokens, cache_write_5m_tokens, cache_write_1h_tokens, output_tokens, web_search_requests, web_fetch_requests, micro_usd, turns, reserved_micro_usd, "
			"price_version, estimated, requester_hmac, requester_key_version) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
		{row.at("id"), now, row.at("created_at"), row.at("session_id"), row.at("launch_kind"), row.at("vendor"), model, row.at("org_tier"), row.at("company_tier"),
			row.at("subject_tier"), row.at("day_key"), row.at("month_key"), spent.input, spent.cache_read, spent.cache_write_5m, spent.cache_write_1h, spent.output,
			spent.web_search, spent.web_fetch, settled.micro_usd, settled.turns, reserved.micro_usd, actual ? Json(price_table_version()) : row.at("price_version"),
			actual ? 0 : 1, row.at("requester_hmac"), row.at("requester_key_version")});
	add_all(tx, row, settled, {-reserved.micro_usd, -reserved.turns}, now);
	tx.exec("DELETE FROM org_budget_reservations WHERE id = ?", {row.at("id")});
}

void log_change(org::Tx& tx, std::int64_t now, const char* action, const std::string& target, const Json& before, const Json& after, const std::string& reason) {
	const auto text = [](const Json& value) { return value.is_null() ? Json(nullptr) : Json(lapilli::json::stringify(value)); };
	tx.exec("INSERT INTO org_budget_admin_log (at, action, target, before_json, after_json, reason) VALUES (?, ?, ?, ?, ?, ?)", {now, action, target, text(before), text(after), reason});
}

std::int64_t count(org::Tx& tx, const std::string& from, const std::vector<Json>& params) {
	return tx.first("SELECT COUNT(*) AS n FROM " + from, params, {"n"})->at("n").get<std::int64_t>();
}

constexpr const char* kLimits = R"(CREATE TABLE org_budget_limits (
	tier_key TEXT PRIMARY KEY, day_set INTEGER NOT NULL DEFAULT 0, day_micro_usd INTEGER, day_turns INTEGER, month_set INTEGER NOT NULL DEFAULT 0, month_micro_usd INTEGER,
	month_turns INTEGER, session_set INTEGER NOT NULL DEFAULT 0, session_micro_usd INTEGER, session_turns INTEGER, reserve_micro_usd INTEGER,
	verified_set INTEGER NOT NULL DEFAULT 0, verified_day_micro_usd INTEGER, verified_day_turns INTEGER, verified_month_micro_usd INTEGER, verified_month_turns INTEGER,
	newcomer_set INTEGER NOT NULL DEFAULT 0, newcomer_day_micro_usd INTEGER, newcomer_day_turns INTEGER, newcomer_month_micro_usd INTEGER, newcomer_month_turns INTEGER,
	max_sessions INTEGER, max_sessions_per_person INTEGER, max_new_requesters_per_day INTEGER, updated_at INTEGER NOT NULL
))";
constexpr const char* kReservations = R"(CREATE TABLE org_budget_reservations (
	id TEXT PRIMARY KEY, created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL, session_id TEXT, launch_kind TEXT NOT NULL CHECK (launch_kind IN ('consult', 'self')),
	vendor TEXT NOT NULL, model TEXT NOT NULL, org_tier TEXT NOT NULL, company_tier TEXT NOT NULL, subject_tier TEXT NOT NULL, day_key TEXT NOT NULL, month_key TEXT NOT NULL,
	micro_usd INTEGER NOT NULL, turns INTEGER NOT NULL, price_version TEXT NOT NULL, requester_hmac TEXT, requester_key_version INTEGER
);
CREATE INDEX idx_org_budget_reservations_expires ON org_budget_reservations(expires_at))";
constexpr const char* kLedger = R"(CREATE TABLE org_budget_ledger (
	id TEXT PRIMARY KEY, at INTEGER NOT NULL, reserved_at INTEGER NOT NULL, session_id TEXT, launch_kind TEXT NOT NULL CHECK (launch_kind IN ('consult', 'self')),
	vendor TEXT NOT NULL, model TEXT NOT NULL, org_tier TEXT NOT NULL, company_tier TEXT NOT NULL, subject_tier TEXT NOT NULL, day_key TEXT NOT NULL, month_key TEXT NOT NULL,
	input_tokens INTEGER NOT NULL DEFAULT 0, cache_read_tokens INTEGER NOT NULL DEFAULT 0, cache_write_5m_tokens INTEGER NOT NULL DEFAULT 0,
	cache_write_1h_tokens INTEGER NOT NULL DEFAULT 0, output_tokens INTEGER NOT NULL DEFAULT 0, web_search_requests INTEGER NOT NULL DEFAULT 0,
	web_fetch_requests INTEGER NOT NULL DEFAULT 0, micro_usd INTEGER NOT NULL, turns INTEGER NOT NULL, reserved_micro_usd INTEGER NOT NULL, price_version TEXT NOT NULL,
	estimated INTEGER NOT NULL DEFAULT 0, requester_hmac TEXT, requester_key_version INTEGER
);
CREATE INDEX idx_org_budget_ledger_at ON org_budget_ledger(at);
CREATE INDEX idx_org_budget_ledger_month ON org_budget_ledger(month_key);
CREATE INDEX idx_org_budget_ledger_session ON org_budget_ledger(session_id))";
constexpr const char* kUsage = R"(CREATE TABLE org_budget_usage (
	tier_key TEXT NOT NULL, period_kind TEXT NOT NULL CHECK (period_kind IN ('day', 'month', 'session')), period_key TEXT NOT NULL, settled_micro_usd INTEGER NOT NULL DEFAULT 0,
	settled_turns INTEGER NOT NULL DEFAULT 0, reserved_micro_usd INTEGER NOT NULL DEFAULT 0, reserved_turns INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL,
	PRIMARY KEY (tier_key, period_kind, period_key)
))";
constexpr const char* kRefusals = R"(CREATE TABLE org_budget_refusals (
	id INTEGER PRIMARY KEY AUTOINCREMENT, bucket_start INTEGER NOT NULL, reason TEXT NOT NULL, stage TEXT NOT NULL CHECK (stage IN ('launch', 'call')), tier_key TEXT,
	company_id TEXT, requester_hmac TEXT NOT NULL DEFAULT '', session_id TEXT, count INTEGER NOT NULL DEFAULT 1, first_at INTEGER NOT NULL, last_at INTEGER NOT NULL,
	UNIQUE (bucket_start, reason, stage, requester_hmac)
);
CREATE INDEX idx_org_budget_refusals_last ON org_budget_refusals(last_at))";
constexpr const char* kNotices = R"(CREATE TABLE org_budget_notices (
	tier_key TEXT NOT NULL, period_kind TEXT NOT NULL CHECK (period_kind IN ('day', 'month')), period_key TEXT NOT NULL, threshold REAL NOT NULL, notified_at INTEGER NOT NULL,
	PRIMARY KEY (tier_key, period_kind, period_key, threshold)
))";
constexpr const char* kAdminLog = R"(CREATE TABLE org_budget_admin_log (
	id INTEGER PRIMARY KEY AUTOINCREMENT, at INTEGER NOT NULL, action TEXT NOT NULL, target TEXT NOT NULL DEFAULT '', before_json TEXT, after_json TEXT, reason TEXT NOT NULL DEFAULT ''
);
CREATE INDEX idx_org_budget_admin_log_at ON org_budget_admin_log(at))";
constexpr const char* kSwitches = R"(CREATE TABLE org_budget_switches (
	name TEXT PRIMARY KEY, enabled INTEGER NOT NULL, reason TEXT NOT NULL DEFAULT '', updated_at INTEGER NOT NULL
))";

} // namespace

bool fits_within(const Amount& used, const Amount& request, const Limit& limit) {
	if (limit.micro_usd && used.micro_usd + request.micro_usd > *limit.micro_usd) return false;
	return !limit.turns || used.turns + request.turns <= *limit.turns;
}

PeriodKeys period_keys(std::int64_t now_ms) {
	using namespace std::chrono;
	const year_month_day date{floor<days>(sys_time<milliseconds>(milliseconds(now_ms + 9 * kHourMs)))};
	char text[16];
	std::snprintf(text, sizeof text, "%04d-%02u-%02u", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
	return {text, std::string(text, 7)};
}

const std::vector<std::string>& budget_integer_columns() {
	static const std::vector<std::string> kColumns = {"day_set", "day_micro_usd", "day_turns", "month_set", "month_micro_usd", "month_turns", "session_set", "session_micro_usd",
		"session_turns", "reserve_micro_usd", "verified_set", "newcomer_set", "max_sessions", "updated_at", "created_at", "expires_at", "micro_usd", "turns", "requester_key_version",
		"at", "reserved_at", "input_tokens", "cache_read_tokens", "cache_write_5m_tokens", "cache_write_1h_tokens", "output_tokens", "web_search_requests", "web_fetch_requests",
		"reserved_micro_usd", "estimated", "settled_micro_usd", "settled_turns", "reserved_turns", "bucket_start", "count", "first_at", "last_at", "enabled", "notified_at"};
	return kColumns;
}

void ensure_budget_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "org_budget_limits", kLimits);
	org::ensure_table(db, "org_budget_reservations", kReservations);
	org::ensure_table(db, "org_budget_ledger", kLedger);
	org::ensure_table(db, "org_budget_usage", kUsage);
	org::ensure_table(db, "org_budget_refusals", kRefusals);
	org::ensure_table(db, "org_budget_notices", kNotices);
	org::ensure_table(db, "org_budget_admin_log", kAdminLog);
	org::ensure_table(db, "org_budget_switches", kSwitches);
}

Reservation BudgetStore::reserve(const std::string& vendor, const std::string& model, const std::string& feature, const std::optional<Amount>& estimate, std::int64_t ttl_ms) {
	const auto now = clock_.now_ms();
	const auto keys = period_keys(now);
	const auto session = "ai:" + feature;
	return store_.write([&](org::Tx& tx) -> Reservation {
		const auto stop = [&](const std::string& reason, const std::string& tier = {}) {
			refuse(tx, reason, tier.empty() ? Json(nullptr) : Json(tier), session, now);
			return Reservation{{}, reason, tier};
		};
		if (const auto row = tx.first("SELECT enabled FROM org_budget_switches WHERE name = 'stop'"); row && row->at("enabled") == 1) return stop("stopped");
		const auto org = org_limits(tx, vendor);
		if (!org || !org->month.micro_usd) return stop("required_limit_missing");
		if (!estimate) return stop("uncountable");
		const auto self = self_limits(tx).value_or(SelfLimits{});
		const auto exceeded = [&](const std::string& tier, const Limit& day, const Limit& month) {
			return !fits_within(used(period_usage(tx, tier, "day", keys.day)), *estimate, day) || !fits_within(used(period_usage(tx, tier, "month", keys.month)), *estimate, month);
		};
		if (exceeded(org_tier(vendor), org->day, org->month)) return stop("org_tier", org_tier(vendor));
		if (exceeded("self", self.day, self.month)) return stop("self_tier", "self");
		const Json row{{"id", clock_.new_uuid()}, {"org_tier", org_tier(vendor)}, {"company_tier", kCompanyTier}, {"subject_tier", "self"}, {"day_key", keys.day},
			{"month_key", keys.month}, {"session_id", session}};
		tx.exec("INSERT INTO org_budget_reservations (id, created_at, expires_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier, day_key, month_key, "
				"micro_usd, turns, price_version, requester_hmac, requester_key_version) VALUES (?, ?, ?, ?, 'self', ?, ?, ?, ?, 'self', ?, ?, ?, ?, ?, NULL, NULL)",
			{row.at("id"), now, now + ttl_ms, session, vendor, model, row.at("org_tier"), kCompanyTier, keys.day, keys.month, estimate->micro_usd, estimate->turns, price_table_version()});
		add_all(tx, row, {}, *estimate, now);
		return {row.at("id").get<std::string>(), {}, {}};
	});
}

void BudgetStore::settle(const std::string& reservation_id, const std::string& model, const std::optional<Usage>& usage) {
	const auto now = clock_.now_ms();
	store_.write([&](org::Tx& tx) {
		const auto row = tx.first("SELECT * FROM org_budget_reservations WHERE id = ?", {reservation_id});
		if (!row) return false;	//期限切れで台帳へ移っている
		const auto actual = usage ? actual_cost(org_key_price(row->at("vendor").get<std::string>(), model), *usage) : std::nullopt;
		finalize(tx, *row, now, model.empty() ? row->at("model").get<std::string>() : model, usage, actual);
		return true;
	});
}

void BudgetStore::release(const std::string& reservation_id) {
	const auto now = clock_.now_ms();
	store_.write([&](org::Tx& tx) {
		const auto row = tx.first("SELECT * FROM org_budget_reservations WHERE id = ?", {reservation_id});
		if (!row) return false;
		add_all(tx, *row, {}, {-*number(*row, "micro_usd"), -*number(*row, "turns")}, now);
		tx.exec("DELETE FROM org_budget_reservations WHERE id = ?", {reservation_id});
		return true;
	});
}

std::optional<std::string> BudgetStore::refusal(const std::string& vendor) {
	if (stop_switch().at("stopped") == true) return "stopped";
	const auto limits = org(vendor);
	if (!limits || !limits->month.micro_usd) return "required_limit_missing";
	const auto full = [&](const std::string& tier, const Limit& day, const Limit& month) {
		const auto now = usage(tier);
		return !fits_within(used(now.day), {1, 1}, day) || !fits_within(used(now.month), {1, 1}, month);
	};
	if (full(org_tier(vendor), limits->day, limits->month)) return "org_tier";
	const auto own = self().value_or(SelfLimits{});
	if (full("self", own.day, own.month)) return "self_tier";
	return std::nullopt;
}

std::size_t BudgetStore::expire() {
	const auto now = clock_.now_ms();
	return store_.write([&](org::Tx& tx) {
		const auto rows = tx.query("SELECT * FROM org_budget_reservations WHERE expires_at <= ? ORDER BY expires_at, id", {now});
		for (const auto& row : rows) finalize(tx, row, now, row.at("model").get<std::string>(), std::nullopt, std::nullopt);
		return rows.size();
	});
}

std::optional<OrgLimits> BudgetStore::org(const std::string& vendor) {
	return store_.read([&](org::Tx& tx) { return org_limits(tx, vendor); });
}
std::optional<SelfLimits> BudgetStore::self() {
	return store_.read([](org::Tx& tx) { return self_limits(tx); });
}
TierUsage BudgetStore::usage(const std::string& tier) {
	const auto keys = period_keys(clock_.now_ms());
	return store_.read([&](org::Tx& tx) { return TierUsage{period_usage(tx, tier, "day", keys.day), period_usage(tx, tier, "month", keys.month)}; });
}
Json BudgetStore::stop_switch() {
	const auto row = store_.read([](org::Tx& tx) { return tx.first("SELECT enabled, reason, updated_at FROM org_budget_switches WHERE name = 'stop'"); });
	if (!row) return Json{{"stopped", false}, {"reason", ""}, {"updated_at", nullptr}};
	return Json{{"stopped", row->at("enabled") == 1}, {"reason", row->at("reason")}, {"updated_at", row->at("updated_at")}};
}

void BudgetStore::put_org(const std::string& vendor, const OrgLimits& limits, const std::string& reason) {
	const auto now = clock_.now_ms();
	const auto json = [&](const OrgLimits& value) {
		return Json{{"vendor", vendor}, {"day", limit_json(value.day)}, {"month", limit_json(value.month)}, {"reserveMicroUsd", value.reserve_micro_usd}};
	};
	store_.write([&](org::Tx& tx) {
		const auto before = org_limits(tx, vendor);
		write_limits(tx, org_tier(vendor), limits.day, limits.month, limits.reserve_micro_usd, now);
		log_change(tx, now, "org.put", org_tier(vendor), before ? json(*before) : Json(nullptr), json(limits), reason);
		return true;
	});
}
void BudgetStore::put_self(const SelfLimits& limits, const std::string& reason) {
	const auto now = clock_.now_ms();
	const auto json = [](const SelfLimits& value) { return Json{{"day", limit_json(value.day)}, {"month", limit_json(value.month)}}; };
	store_.write([&](org::Tx& tx) {
		const auto before = self_limits(tx);
		write_limits(tx, "self", limits.day, limits.month, nullptr, now);
		log_change(tx, now, "self.put", "self", before ? json(*before) : Json(nullptr), json(limits), reason);
		return true;
	});
}
void BudgetStore::put_stop(bool stopped, const std::string& reason) {
	const auto now = clock_.now_ms();
	store_.write([&](org::Tx& tx) {
		const auto row = tx.first("SELECT enabled FROM org_budget_switches WHERE name = 'stop'");
		tx.exec("INSERT INTO org_budget_switches (name, enabled, reason, updated_at) VALUES ('stop', ?, ?, ?) "
				"ON CONFLICT(name) DO UPDATE SET enabled = excluded.enabled, reason = excluded.reason, updated_at = excluded.updated_at",
			{stopped ? 1 : 0, reason, now});
		log_change(tx, now, "stop.put", "stop", Json{{"stopped", row && row->at("enabled") == 1}}, Json{{"stopped", stopped}}, reason);
		return true;
	});
}

BudgetStore::Rows BudgetStore::ledger(std::optional<double> since, const std::optional<std::string>& company_tier, const Page& page) {
	std::string where;
	std::vector<Json> params;
	const auto add = [&](const char* condition, Json value) {
		where += (where.empty() ? " WHERE " : " AND ") + std::string(condition);
		params.push_back(std::move(value));
	};
	if (since) add("at >= ?", *since);
	if (company_tier) add("company_tier = ?", *company_tier);
	return store_.read([&](org::Tx& tx) {
		const auto total = count(tx, "org_budget_ledger" + where, params);
		params.push_back(page.limit);
		params.push_back(page.offset);
		return Rows{tx.query("SELECT * FROM org_budget_ledger" + where + " ORDER BY at DESC, id DESC LIMIT ? OFFSET ?", params), total};
	});
}
BudgetStore::Rows BudgetStore::refusals(std::optional<double> since, const Page& page) {
	const std::string where = since ? " WHERE last_at >= ?" : "";
	std::vector<Json> params;
	if (since) params.push_back(*since);
	return store_.read([&](org::Tx& tx) {
		const auto total = count(tx, "org_budget_refusals" + where, params);
		params.push_back(page.limit);
		params.push_back(page.offset);
		return Rows{tx.query("SELECT * FROM org_budget_refusals" + where + " ORDER BY last_at DESC, id DESC LIMIT ? OFFSET ?", params, {"id"}), total};
	});
}
BudgetStore::Rows BudgetStore::admin_log(const Page& page) {
	return store_.read([&](org::Tx& tx) {
		return Rows{tx.query("SELECT * FROM org_budget_admin_log ORDER BY at DESC, id DESC LIMIT ? OFFSET ?", {page.limit, page.offset}, {"id"}), count(tx, "org_budget_admin_log", {})};
	});
}

std::vector<std::string> BudgetStore::due_notices() {
	const auto now = clock_.now_ms();
	const auto keys = period_keys(now);
	return store_.write([&](org::Tx& tx) {
		std::vector<std::string> notices;
		const auto look = [&](const std::string& tier, const std::string& name, const Limit& limit, const char* kind, const std::string& key) {
			if (!limit.micro_usd || *limit.micro_usd <= 0) return;
			const auto settled = period_usage(tx, tier, kind, key).settled.micro_usd;
			std::optional<double> reached;
			for (const double threshold : kNoticeThresholds) {
				if (static_cast<double>(settled) < static_cast<double>(*limit.micro_usd) * threshold) continue;
				if (tx.exec("INSERT INTO org_budget_notices (tier_key, period_kind, period_key, threshold, notified_at) VALUES (?, ?, ?, ?, ?) ON CONFLICT DO NOTHING", {tier, kind, key, threshold, now}) > 0) reached = threshold;
			}
			if (!reached) return;
			notices.push_back(name + " (" + (std::string_view(kind) == "day" ? "今日" : "今月") + ")の AI の予算が上限に" + (*reached >= 1 ? "達しました" : "近づきました") + "。WebUI で確かめてください。");
		};
		for (const auto* vendor : kVendors) {
			const auto limits = org_limits(tx, vendor);
			if (!limits) continue;
			const auto name = std::string("組織 (") + (std::string_view(vendor) == "anthropic" ? "Anthropic" : "OpenAI") + ")";
			look(org_tier(vendor), name, limits->day, "day", keys.day);
			look(org_tier(vendor), name, limits->month, "month", keys.month);
		}
		if (const auto limits = self_limits(tx)) {
			look("self", "Cc 自身", limits->day, "day", keys.day);
			look("self", "Cc 自身", limits->month, "month", keys.month);
		}
		return notices;
	});
}

} // namespace concordia::ai
