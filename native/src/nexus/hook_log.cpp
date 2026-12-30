// Domain: nexus-intake
#include "nexus/hook_log.hpp"

#include "nexus/secret_shapes.hpp"
#include "nexus/usage.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 256 * 1024;
constexpr std::size_t kMaxEvents = 500;
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kMaxDurationMs = kDayMs;
constexpr std::int64_t kSweepRows = 2000;

constexpr const char* kDdl = R"(CREATE TABLE nexus_hook_events (
	id INTEGER PRIMARY KEY AUTOINCREMENT, site_id TEXT NOT NULL, event_id TEXT NOT NULL, run_id TEXT NOT NULL, hook TEXT NOT NULL,
	event TEXT NOT NULL CHECK (event IN ('inject', 'gate', 'block', 'start_prompt', 'override')), decision TEXT NOT NULL CHECK (decision IN ('allow', 'deny', 'warn')),
	tool TEXT, reason_code TEXT, project_key TEXT, occurred_at INTEGER NOT NULL, duration_ms INTEGER NOT NULL, received_at INTEGER NOT NULL,
	UNIQUE (site_id, event_id)
);
CREATE INDEX idx_nexus_hook_events_time ON nexus_hook_events(occurred_at);
CREATE INDEX idx_nexus_hook_events_site ON nexus_hook_events(site_id, occurred_at))";

//名前だけの欄。英字で始まる英数字と _ - だけなので、コマンドの文やファイルの道は入らない
std::string name(const Json& object, const std::string& path, const char* key, bool lower_only) {
	auto value = body::text(object, path, key, 1, 64);
	const auto letter = [&](char c) { return (c >= 'a' && c <= 'z') || (!lower_only && c >= 'A' && c <= 'Z'); };
	const bool plain = letter(value[0]) && std::all_of(value.begin(), value.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '-' || (!lower_only && c == '_'); });
	if (!plain) body::fail(path + "." + key + (lower_only ? ": only a lowercase word of letters, digits and - is allowed" : ": only a name of letters, digits, _ and - is allowed"));
	if (find_secret_shape(value)) body::fail(path + "." + key + ": looks like a credential");
	return value;
}

HookEvent read_event(const Json& value, const std::string& path, std::int64_t now_ms) {
	body::strict(value, path, {"eventId", "runId", "hook", "event", "decision", "tool", "reasonCode", "projectKey", "occurredAt", "durationMs"});
	HookEvent out;
	out.event_id = body::token(value, path, "eventId", 200);
	out.run_id = body::token(value, path, "runId", 200);
	out.hook = name(value, path, "hook", false);
	out.event = body::one_of(value, path, "event", {"inject", "gate", "block", "start_prompt", "override"});
	out.decision = body::one_of(value, path, "decision", {"allow", "deny", "warn"});
	if (value.contains("tool")) out.tool = name(value, path, "tool", false);
	if (value.contains("reasonCode")) out.reason_code = name(value, path, "reasonCode", true);
	out.project_key = body::optional_text(value, path, "projectKey", 1, 100);
	if (out.project_key && out.project_key->find_first_of("\n\t") != std::string::npos) body::fail(path + ".projectKey: must be one line");
	body::iso_time(value, path, "occurredAt", &out.occurred_at);
	if (out.occurred_at < 0 || out.occurred_at > now_ms + kFutureSlackMs) body::fail(path + ".occurredAt: out of range");
	out.duration_ms = body::optional_count(value, path, "durationMs", kMaxDurationMs).value_or(0);
	return out;
}

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "nexus_hook_events", kDdl);
	return db;
}

//site_id IN (...) を足す。1 つも無ければ何も当たらない条件にする
void add_sites(std::string& where, std::vector<Json>& params, const std::optional<std::vector<std::string>>& sites) {
	if (!sites) return;
	where += " AND site_id IN (";
	for (std::size_t i = 0; i < sites->size(); ++i) {
		where += i ? ", ?" : "?";
		params.emplace_back((*sites)[i]);
	}
	where += ")";
}

} // namespace

Parsed<std::vector<HookEvent>> parse_hook_report(std::string_view text, std::int64_t now_ms) {
	try {
		const Json root = body::parse(text, kMaxBody);
		const std::string top = "body";
		body::strict(root, top, {"schemaVersion", "events"});
		body::schema_version(root, top);
		const Json& items = body::array(root, top, "events", kMaxEvents);
		std::vector<HookEvent> events;
		std::set<std::string> seen;
		for (std::size_t i = 0; i < items.size(); ++i) {
			const std::string path = "body.events[" + std::to_string(i) + "]";
			auto event = read_event(items[i], path, now_ms);
			if (!seen.insert(event.event_id).second) body::fail(path + ".eventId: duplicated");
			events.push_back(std::move(event));
		}
		return {std::move(events), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

HookLogStore::HookLogStore(lapilli::sqlite::Database db, std::int64_t keep_days)
	: store_(with_schema(std::move(db)), {"occurred_at", "duration_ms", "count"}), keep_days_(keep_days) {}

std::int64_t HookLogStore::cutoff(std::int64_t now_ms) const { return now_ms - keep_days_ * kDayMs; }

HookLogStore::ApplyResult HookLogStore::apply(const std::string& site_id, const std::vector<HookEvent>& events, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		ApplyResult result;
		for (const auto& event : events) {
			const bool kept = event.occurred_at >= cutoff(now_ms) &&
				tx.exec("INSERT INTO nexus_hook_events (site_id, event_id, run_id, hook, event, decision, tool, reason_code, project_key, occurred_at, duration_ms, received_at) "
						"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(site_id, event_id) DO NOTHING",
					{site_id, event.event_id, event.run_id, event.hook, event.event, event.decision, org::or_null(event.tool), org::or_null(event.reason_code),
						org::or_null(event.project_key), event.occurred_at, event.duration_ms, now_ms}) > 0;
			++(kept ? result.accepted : result.ignored);
		}
		return result;
	});
}

std::vector<Json> HookLogStore::recent(const HookQuery& query, std::int64_t now_ms) {
	std::string where = "occurred_at >= ?";
	std::vector<Json> params = {cutoff(now_ms)};
	add_sites(where, params, query.sites);
	for (const auto& [column, value] : {std::pair{"run_id", &query.run_id}, std::pair{"decision", &query.decision}, std::pair{"event", &query.event}}) {
		if (!*value) continue;
		where += std::string(" AND ") + column + " = ?";
		params.emplace_back(**value);
	}
	params.emplace_back(query.limit);
	const auto rows = store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM nexus_hook_events WHERE " + where + " ORDER BY occurred_at DESC, id DESC LIMIT ?", params); });
	std::vector<Json> out;
	out.reserve(rows.size());
	for (const auto& row : rows) {
		const auto text = [&](const char* column) { return org::text_of(row, column).value_or(""); };
		out.push_back(Json{{"id", text("site_id") + "/" + text("event_id")}, {"session_id", text("run_id")}, {"project", text("project_key")}, {"hook", text("hook")}, {"event", text("event")},
			{"tool", text("tool")}, {"action", ""}, {"repo", ""}, {"rule", text("reason_code")}, {"decision", text("decision")}, {"reason", ""}, {"detail_json", "{}"},
			{"ms", row.at("duration_ms")}, {"created_at", row.at("occurred_at")}, {"site_id", text("site_id")}});
	}
	return out;
}

std::vector<Json> HookLogStore::summary(const std::optional<std::vector<std::string>>& sites, std::int64_t now_ms) {
	std::string where = "occurred_at >= ?";
	std::vector<Json> params = {cutoff(now_ms)};
	add_sites(where, params, sites);
	return store_.read([&](org::Tx& tx) { return tx.query("SELECT decision, COUNT(*) AS count FROM nexus_hook_events WHERE " + where + " GROUP BY decision ORDER BY decision", params); });
}

std::int64_t HookLogStore::sweep(std::int64_t now_ms) {
	//1 回の書き込みを短く保つ (ほかの書き手を待たせない)
	std::int64_t removed = 0;
	while (true) {
		const auto chunk = store_.write([&](org::Tx& tx) {
			return tx.exec("DELETE FROM nexus_hook_events WHERE id IN (SELECT id FROM nexus_hook_events WHERE occurred_at < ? LIMIT ?)", {cutoff(now_ms), kSweepRows});
		});
		removed += chunk;
		if (chunk < kSweepRows) return removed;
	}
}

} // namespace concordia::nexus
