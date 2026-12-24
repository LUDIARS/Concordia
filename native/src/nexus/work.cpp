// Domain: nexus-intake
#include "nexus/work.hpp"

#include "nexus/secret_shapes.hpp"
#include "nexus/usage.hpp"

#include <lapilli/text.hpp>

#include <set>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 256 * 1024;
constexpr std::size_t kMaxItems = 200;
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

constexpr const char* kDdl = R"(CREATE TABLE nexus_work_items (
	site_id TEXT NOT NULL, work_id TEXT NOT NULL, revision INTEGER NOT NULL, run_id TEXT, project_key TEXT, title TEXT NOT NULL,
	state TEXT NOT NULL CHECK (state IN ('active', 'waiting', 'blocked', 'done', 'stopped')), started_at INTEGER, updated_at INTEGER NOT NULL, received_at INTEGER NOT NULL,
	PRIMARY KEY (site_id, work_id)
);
CREATE INDEX idx_nexus_work_items_received ON nexus_work_items(received_at))";

std::string one_line(const Json& value, const std::string& path, const char* key, std::size_t max_bytes) {
	auto text = body::text(value, path, key, 1, max_bytes);
	if (text.find_first_of("\n\t") != std::string::npos) body::fail(path + "." + key + ": must be one line");
	return text;
}

WorkItem read_item(const Json& value, const std::string& path, std::int64_t now_ms) {
	body::strict(value, path, {"workId", "revision", "runId", "projectKey", "title", "state", "startedAt", "updatedAt"});
	WorkItem out;
	out.work_id = body::token(value, path, "workId", 200);
	out.revision = body::count(value, path, "revision", 9'007'199'254'740'991);
	out.run_id = body::optional_token(value, path, "runId", 200);
	if (value.contains("projectKey")) out.project_key = one_line(value, path, "projectKey", 100);
	out.title = lapilli::text::js_trim(one_line(value, path, "title", kWorkTitleChars * 4));
	//長い題は切らずに断る (会話や指示の文をそのまま送る作りに気づけるように)
	if (out.title.empty() || lapilli::text::js_length(out.title) > kWorkTitleChars) body::fail(path + ".title: must be 1.." + std::to_string(kWorkTitleChars) + " characters");
	if (const auto shape = find_secret_shape(out.title)) body::fail(path + ".title: looks like a credential (" + std::string(*shape) + ")");
	out.state = body::one_of(value, path, "state", {"active", "waiting", "blocked", "done", "stopped"});
	body::iso_time(value, path, "updatedAt", &out.updated_at);
	if (out.updated_at < 0 || out.updated_at > now_ms + kFutureSlackMs) body::fail(path + ".updatedAt: out of range");
	if (value.contains("startedAt")) {
		std::int64_t started = 0;
		body::iso_time(value, path, "startedAt", &started);
		if (started < 0 || started > out.updated_at) body::fail(path + ".startedAt: must not be after updatedAt");
		out.started_at = started;
	}
	return out;
}

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "nexus_work_items", kDdl);
	return db;
}

} // namespace

bool is_finished(const std::string& state) { return state == "done" || state == "stopped"; }

Parsed<WorkReport> parse_work_report(std::string_view text, std::int64_t now_ms) {
	try {
		const Json root = body::parse(text, kMaxBody);
		const std::string top = "body";
		body::strict(root, top, {"schemaVersion", "complete", "items"});
		body::schema_version(root, top);
		WorkReport report;
		report.complete = body::boolean(root, top, "complete");
		const Json& items = body::array(root, top, "items", kMaxItems);
		std::set<std::string> seen;
		for (std::size_t i = 0; i < items.size(); ++i) {
			const std::string path = "body.items[" + std::to_string(i) + "]";
			auto item = read_item(items[i], path, now_ms);
			if (!seen.insert(item.work_id).second) body::fail(path + ".workId: duplicated");
			report.items.push_back(std::move(item));
		}
		return {std::move(report), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

WorkStore::WorkStore(lapilli::sqlite::Database db, std::int64_t keep_days)
	: store_(with_schema(std::move(db)), {"revision", "started_at", "updated_at", "received_at"}), keep_ms_(keep_days * kDayMs) {}

WorkStore::ApplyResult WorkStore::apply(const std::string& site_id, const WorkReport& report, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		ApplyResult result;
		std::set<std::string> listed;
		for (const auto& item : report.items) {
			listed.insert(item.work_id);
			//同じ revision は書き直す (中身は同じで、受けた時刻だけが新しくなる)
			const auto changed = tx.exec("INSERT INTO nexus_work_items (site_id, work_id, revision, run_id, project_key, title, state, started_at, updated_at, received_at) "
										 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(site_id, work_id) DO UPDATE SET revision = excluded.revision, run_id = excluded.run_id, "
										 "project_key = excluded.project_key, title = excluded.title, state = excluded.state, started_at = excluded.started_at, "
										 "updated_at = excluded.updated_at, received_at = excluded.received_at WHERE excluded.revision >= nexus_work_items.revision",
				{site_id, item.work_id, item.revision, org::or_null(item.run_id), org::or_null(item.project_key), item.title, item.state,
					item.started_at ? Json(*item.started_at) : Json(nullptr), item.updated_at, now_ms});
			++(changed > 0 ? result.accepted : result.ignored);
		}
		if (!report.complete) return result;
		for (const auto& row : tx.query("SELECT work_id, state FROM nexus_work_items WHERE site_id = ?", {site_id})) {
			const auto work_id = row.at("work_id").get<std::string>();
			if (is_finished(row.at("state").get<std::string>()) || listed.contains(work_id)) continue;
			tx.exec("DELETE FROM nexus_work_items WHERE site_id = ? AND work_id = ?", {site_id, work_id});
			++result.removed;
		}
		return result;
	});
}

std::vector<WorkRow> WorkStore::rows(std::int64_t now_ms) {
	const auto found = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM nexus_work_items WHERE received_at >= ? ORDER BY updated_at DESC, site_id, work_id", {now_ms - keep_ms_});
	});
	std::vector<WorkRow> out;
	out.reserve(found.size());
	for (const auto& row : found) {
		WorkRow item;
		item.site_id = row.at("site_id").get<std::string>();
		item.item = {row.at("work_id").get<std::string>(), row.at("revision").get<std::int64_t>(), org::text_of(row, "run_id"), org::text_of(row, "project_key"),
			row.at("title").get<std::string>(), row.at("state").get<std::string>(), std::nullopt, row.at("updated_at").get<std::int64_t>()};
		if (!row.at("started_at").is_null()) item.item.started_at = row.at("started_at").get<std::int64_t>();
		item.received_at = row.at("received_at").get<std::int64_t>();
		out.push_back(std::move(item));
	}
	return out;
}

std::int64_t WorkStore::sweep(std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM nexus_work_items WHERE received_at < ?", {now_ms - keep_ms_}); });
}

std::int64_t WorkStore::forget(const std::string& site_id) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM nexus_work_items WHERE site_id = ?", {site_id}); });
}

} // namespace concordia::nexus
