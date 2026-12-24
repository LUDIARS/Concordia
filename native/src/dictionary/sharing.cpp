// Domain: org-dictionary
// @spec Cc の組織の辞書を Nexus が受け取る約束 (v1)
#include "dictionary/sharing.hpp"

#include "dictionary/builtin.hpp"
#include "dictionary/secret_scan.hpp"
#include "dictionary/sharing_sources.hpp"
#include "shared/redact.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>
#include <map>

namespace concordia::dictionary {

namespace {

using org::Store;
using org::Tx;
using Key = std::pair<std::string, std::string>;	//種類と名前

constexpr const char* kVersions = "CREATE TABLE org_dictionary_versions(seq INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT NOT NULL,name TEXT NOT NULL,version INTEGER NOT NULL,"
								  "title TEXT NOT NULL,summary TEXT NOT NULL,meta TEXT NOT NULL,content TEXT NOT NULL,sha256 TEXT NOT NULL,size_bytes INTEGER NOT NULL,"
								  "executable INTEGER NOT NULL,removed INTEGER NOT NULL,managed_by TEXT NOT NULL,origin TEXT NOT NULL,actor TEXT NOT NULL,note TEXT NOT NULL,"
								  "created_at INTEGER NOT NULL,UNIQUE(kind, name, version))";
constexpr const char* kInstalls = "CREATE TABLE org_dictionary_installs(site_id TEXT NOT NULL,kind TEXT NOT NULL,name TEXT NOT NULL,version INTEGER NOT NULL,sha256 TEXT NOT NULL,"
								  "decision TEXT NOT NULL CHECK(decision IN ('installed', 'declined', 'removed')),reason TEXT,decided_at INTEGER NOT NULL,"
								  "received_at INTEGER NOT NULL,PRIMARY KEY(site_id, kind, name, version));"
								  "CREATE INDEX idx_org_dictionary_installs_item ON org_dictionary_installs(kind, name)";
//content を除いた列
constexpr const char* kColumns = "v.seq, v.kind, v.name, v.version, v.title, v.summary, v.meta, v.sha256, v.size_bytes, v.executable, v.removed, v.managed_by, v.origin, v.actor,"
								 " v.note, v.created_at";
constexpr const char* kLatest = " FROM org_dictionary_versions v WHERE v.version = (SELECT MAX(w.version) FROM org_dictionary_versions w WHERE w.kind = v.kind AND w.name = v.name)";

std::optional<Json> latest(Tx& tx, const std::string& kind, const std::string& name) {
	return tx.first("SELECT * FROM org_dictionary_versions WHERE kind = ? AND name = ? ORDER BY version DESC LIMIT 1", {kind, name});
}
std::optional<Json> version_row(Tx& tx, const std::string& kind, const std::string& name, std::int64_t version) {
	return tx.first("SELECT * FROM org_dictionary_versions WHERE kind = ? AND name = ? AND version = ?", {kind, name, version});
}
std::int64_t version_of(const std::optional<Json>& row) { return row ? row->at("version").get<std::int64_t>() : 0; }
bool is_removed(const Json& row) { return row.at("removed") == 1; }

Json append(Tx& tx, const SharedEntry& entry, std::int64_t version, const Change& change) {
	tx.exec("INSERT INTO org_dictionary_versions(kind, name, version, title, summary, meta, content, sha256, size_bytes, executable, removed, managed_by, origin, actor, note, created_at)"
			" VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?, ?, ?, ?, ?)",
		{entry.kind, entry.name, version, entry.title, entry.summary, lapilli::json::stringify(entry.meta), entry.content, lapilli::crypto::sha256_hex(entry.content),
			static_cast<std::int64_t>(entry.content.size()), is_executable(entry.kind) ? 1 : 0, entry.managed_by, entry.origin, change.actor, change.note, change.now_ms});
	return latest(tx, entry.kind, entry.name).value();
}

//「消した」という版。中身は空
Json append_removed(Tx& tx, const Json& last, const Change& change) {
	const auto kind = last.at("kind").get<std::string>();
	const auto name = last.at("name").get<std::string>();
	tx.exec("INSERT INTO org_dictionary_versions(kind, name, version, title, summary, meta, content, sha256, size_bytes, executable, removed, managed_by, origin, actor, note, created_at)"
			" VALUES (?, ?, ?, ?, ?, '{}', '', ?, 0, ?, 1, ?, ?, ?, ?, ?)",
		{kind, name, last.at("version").get<std::int64_t>() + 1, last.at("title"), last.at("summary"), lapilli::crypto::sha256_hex(""), last.at("executable"), last.at("managed_by"),
			last.at("origin"), change.actor, change.note, change.now_ms});
	return latest(tx, kind, name).value();
}

bool same(const Json& row, const SharedEntry& entry) {
	return !is_removed(row) && row.at("content") == Json(entry.content) && row.at("title") == Json(entry.title) && row.at("summary") == Json(entry.summary) &&
		row.at("meta") == Json(lapilli::json::stringify(entry.meta)) && row.at("origin") == Json(entry.origin) && row.at("managed_by") == Json(entry.managed_by);
}

std::optional<std::string> withheld_reason(const SharedEntry& entry) {
	for (const auto* text : {&entry.content, &entry.title, &entry.summary}) {
		if (const auto found = find_secret(std::string_view(*text))) return found->reason;
	}
	//JSON の中身は、改行などの符号を戻してからも見る
	if (!is_json_kind(entry.kind)) return std::nullopt;
	const auto found = find_secret(lapilli::json::parse(entry.content));
	return found ? std::optional(found->reason) : std::nullopt;
}

struct Plan {
	std::vector<std::pair<SharedEntry, std::int64_t>> added;	//中身と新しい版の番号
	std::vector<Json> removed;	//今の最新の行
	std::vector<Withheld> withheld;
};

Plan plan_sync(Tx& tx) {
	std::map<Key, Json> rows;
	for (auto& row : tx.query(std::string("SELECT v.*") + kLatest + " AND v.managed_by <> 'dictionary'")) {
		rows.emplace(Key{row.at("kind").get<std::string>(), row.at("name").get<std::string>()}, row);
	}
	Plan plan;
	for (auto& entry : mirrored_entries(tx)) {
		const auto found = rows.find({entry.kind, entry.name});
		if (auto reason = withheld_reason(entry)) {
			//前に配った版はそのまま残す (鍵の入った新しい版だけを止める)
			plan.withheld.push_back({entry.kind, entry.name, std::move(*reason)});
		} else if (found == rows.end()) {
			plan.added.emplace_back(std::move(entry), 1);
			continue;
		} else if (!same(found->second, entry)) {
			const auto next = found->second.at("version").get<std::int64_t>() + 1;
			rows.erase(found);
			plan.added.emplace_back(std::move(entry), next);
			continue;
		}
		if (found != rows.end()) rows.erase(found);
	}
	for (auto& [key, row] : rows) {
		if (!is_removed(row)) plan.removed.push_back(std::move(row));
	}
	return plan;
}

void apply_plan(Tx& tx, const Plan& plan, const Change& change) {
	for (const auto& [entry, version] : plan.added) append(tx, entry, version, change);
	for (const auto& row : plan.removed) append_removed(tx, row, change);
}

Change noticed(const Change& change) { return {change.now_ms, "sync", "別の口の編集"}; }

ShareResult conflict(const std::optional<Json>& row) { return {row.value_or(Json(nullptr)), "version_conflict"}; }

//印: <seq>.<その行のハッシュの頭>。DB を戻したり入れ替えたりして行が違えば合わない
std::string cursor_of(const Json& row) {
	return std::to_string(row.at("seq").get<std::int64_t>()) + "." +
		lapilli::crypto::sha256_hex(row.at("kind").get<std::string>() + "\n" + row.at("name").get<std::string>() + "\n" + std::to_string(row.at("version").get<std::int64_t>()) + "\n" +
			row.at("sha256").get<std::string>()).substr(0, 12);
}
constexpr std::string_view kEmptyCursor = "0.";

std::optional<std::int64_t> read_cursor(Tx& tx, const std::string& cursor) {
	if (cursor == kEmptyCursor) return 0;
	std::int64_t seq = 0;
	const auto parsed = std::from_chars(cursor.data(), cursor.data() + cursor.size(), seq);
	if (parsed.ec != std::errc() || seq < 1) return std::nullopt;
	const auto row = tx.first("SELECT seq, kind, name, version, sha256 FROM org_dictionary_versions WHERE seq = ?", {seq});
	return row && cursor_of(*row) == cursor ? std::optional(seq) : std::nullopt;
}

} // namespace

void ensure_sharing_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "org_dictionary_versions", kVersions);
	org::ensure_table(db, "org_dictionary_installs", kInstalls);
}

std::vector<std::string> sharing_integer_columns() {
	return {"updated_at", "created_at", "version_id", "parent_version_id", "is_active", "call_only", "forum_tag", "review_only", "sort_order", "archived_at",
		"use_requester_profile", "intake_enabled", "active", "builtin", "tick_sec", "cooldown_sec", "seq", "version", "size_bytes", "executable", "removed", "decided_at",
		"received_at"};
}

const std::vector<std::string>& share_kinds() {
	static const std::vector<std::string> kKinds = {"hook", "inject", "rule", "setting", "skill", "template", "tool"};
	return kKinds;
}
bool is_share_kind(std::string_view kind) { return std::find(share_kinds().begin(), share_kinds().end(), kind) != share_kinds().end(); }
bool is_executable(std::string_view kind) { return kind == "hook" || kind == "tool" || kind == "setting"; }
bool is_json_kind(std::string_view kind) { return kind != "skill" && kind != "inject"; }

std::optional<std::string> edit_place(std::string_view kind, const std::string& name) {
	if (kind == "rule") return name.starts_with("operation.") ? "/v1/rules" : "/v1/harness-rules";
	if (kind == "inject" && find_inject_definition(name)) return "/v1/admin/inject-sources/" + name;
	return std::nullopt;
}

std::vector<Withheld> sync_shared(Store& store, const Change& change) {
	auto plan = store.read([](Tx& tx) { return plan_sync(tx); });
	if (plan.added.empty() && plan.removed.empty()) return std::move(plan.withheld);
	return store.write([&](Tx& tx) {
		auto fresh = plan_sync(tx);
		apply_plan(tx, fresh, change);
		return std::move(fresh.withheld);
	});
}

std::vector<Json> list_shared(Store& store, const ListQuery& query) {
	std::string sql = std::string("SELECT ") + (query.with_content ? "v.*" : kColumns) + kLatest;
	std::vector<Json> params;
	if (!query.include_removed) sql += " AND v.removed = 0";
	if (query.kind) {
		sql += " AND v.kind = ?";
		params.emplace_back(*query.kind);
	}
	return store.read([&](Tx& tx) { return tx.query(sql + " ORDER BY v.kind, v.name", params); });
}

std::optional<Json> find_shared(Store& store, const std::string& kind, const std::string& name) {
	return store.read([&](Tx& tx) { return latest(tx, kind, name); });
}
std::optional<Json> find_shared_version(Store& store, const std::string& kind, const std::string& name, std::int64_t version) {
	return store.read([&](Tx& tx) { return version_row(tx, kind, name, version); });
}
std::vector<Json> shared_versions(Store& store, const std::string& kind, const std::string& name) {
	return store.read([&](Tx& tx) {
		return tx.query(std::string("SELECT ") + kColumns + " FROM org_dictionary_versions v WHERE v.kind = ? AND v.name = ? ORDER BY v.version DESC", {kind, name});
	});
}

ShareResult publish_shared(Store& store, const Draft& draft, std::int64_t expected, const Change& change) {
	if (edit_place(draft.kind, draft.name)) return {nullptr, "edit_elsewhere"};
	return store.write([&](Tx& tx) -> ShareResult {
		if (draft.kind == "template") {
			apply_plan(tx, plan_sync(tx), noticed(change));
			const auto last = latest(tx, draft.kind, draft.name);
			if (version_of(last) != expected) return conflict(last);
			write_template(tx, draft.name, draft.title, draft.summary, lapilli::json::parse(draft.content), change.now_ms, shared::random_uuid());
			apply_plan(tx, plan_sync(tx), change);
			return {latest(tx, draft.kind, draft.name).value(), {}};
		}
		const SharedEntry entry{draft.kind, draft.name, draft.title, draft.summary, Json::object(), draft.content, "dictionary", "organization"};
		const auto last = latest(tx, draft.kind, draft.name);
		if (version_of(last) != expected) return conflict(last);
		if (last && same(*last, entry)) return {*last, {}};
		return {append(tx, entry, expected + 1, change), {}};
	});
}

ShareResult remove_shared(Store& store, const std::string& kind, const std::string& name, std::int64_t expected, const Change& change) {
	if (edit_place(kind, name)) return {nullptr, "edit_elsewhere"};
	return store.write([&](Tx& tx) -> ShareResult {
		if (kind == "template") apply_plan(tx, plan_sync(tx), noticed(change));
		const auto last = latest(tx, kind, name);
		if (!last) return {nullptr, "not_found"};
		if (version_of(last) != expected) return conflict(last);
		if (is_removed(*last)) return {*last, "already_removed"};
		if (kind != "template") return {append_removed(tx, *last, change), {}};
		retire_template(tx, name, change.now_ms);
		apply_plan(tx, plan_sync(tx), change);
		return {latest(tx, kind, name).value(), {}};
	});
}

ShareResult restore_shared(Store& store, const std::string& kind, const std::string& name, std::int64_t version, std::int64_t expected, const Change& change) {
	if (edit_place(kind, name)) return {nullptr, "edit_elsewhere"};
	const auto past = find_shared_version(store, kind, name, version);
	if (!past) return {nullptr, find_shared(store, kind, name) ? "version_not_found" : "not_found"};
	if (is_removed(*past)) return {nullptr, "version_not_found"};
	const Draft draft{kind, name, past->at("title").get<std::string>(), past->at("summary").get<std::string>(), past->at("content").get<std::string>()};
	return publish_shared(store, draft, expected, change);
}

// ---- Nexus の側 ----

Manifest manifest(Store& store, const std::optional<std::string>& since) {
	return store.read([&](Tx& tx) {
		Manifest out;
		const auto from = since ? read_cursor(tx, *since) : std::nullopt;
		out.complete = !from;
		const auto head = tx.first("SELECT seq, kind, name, version, sha256 FROM org_dictionary_versions ORDER BY seq DESC LIMIT 1");
		out.cursor = head ? cursor_of(*head) : std::string(kEmptyCursor);
		//全部の一覧には消した物を入れない (本人の側は、一覧に無い物を消えた物として扱う)。差分には入れる
		out.rows = from ? tx.query(std::string("SELECT ") + kColumns + kLatest + " AND v.seq > ? ORDER BY v.kind, v.name", {*from})
						: tx.query(std::string("SELECT ") + kColumns + kLatest + " AND v.removed = 0 ORDER BY v.kind, v.name");
		return out;
	});
}

InstallOutcome apply_installs(Store& store, const std::string& site_id, const std::vector<InstallReport>& reports, std::int64_t now_ms) {
	return store.write([&](Tx& tx) {
		InstallOutcome out;
		for (std::size_t i = 0; i < reports.size(); ++i) {
			const auto& report = reports[i];
			const auto row = version_row(tx, report.kind, report.name, report.version);
			if (!row || is_removed(*row)) {
				out.rejected.emplace_back(i, "unknown_version");
				continue;
			}
			if (row->at("sha256") != Json(report.sha256)) {
				out.rejected.emplace_back(i, "hash_mismatch");
				continue;
			}
			//本人の書いた理由は、鍵の形を伏せてから残す
			const Json reason = report.reason ? Json(shared::redact_secrets(*report.reason)) : Json(nullptr);
			const auto changed = tx.exec("INSERT INTO org_dictionary_installs(site_id, kind, name, version, sha256, decision, reason, decided_at, received_at)"
										 " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(site_id, kind, name, version) DO UPDATE SET decision = excluded.decision,"
										 " reason = excluded.reason, decided_at = excluded.decided_at, received_at = excluded.received_at WHERE excluded.decided_at > decided_at",
				{site_id, report.kind, report.name, report.version, report.sha256, report.decision, reason, report.decided_at, now_ms});
			++(changed > 0 ? out.accepted : out.ignored);
		}
		return out;
	});
}

std::vector<Json> install_states(Store& store, const InstallQuery& query) {
	std::string where;
	std::vector<Json> params;
	const auto filter = [&](const char* column, const std::optional<std::string>& value) {
		if (!value) return;
		where += (where.empty() ? " WHERE i." : " AND i.") + std::string(column) + " = ?";
		params.emplace_back(*value);
	};
	filter("site_id", query.site_id);
	filter("kind", query.kind);
	filter("name", query.name);
	const auto rows = store.read([&](Tx& tx) {
		return tx.query("SELECT i.*, (SELECT v.version FROM org_dictionary_versions v WHERE v.kind = i.kind AND v.name = i.name ORDER BY v.version DESC LIMIT 1) AS latest_version,"
						" (SELECT v.removed FROM org_dictionary_versions v WHERE v.kind = i.kind AND v.name = i.name ORDER BY v.version DESC LIMIT 1) AS gone"
						" FROM org_dictionary_installs i" + where + " ORDER BY i.site_id, i.kind, i.name, i.decided_at DESC, i.version DESC", params, {"latest_version", "gone"});
	});
	std::vector<Json> out;
	for (std::size_t at = 0; at < rows.size();) {
		const auto& first = rows[at];
		const Json* placed = nullptr;	//入れた・外したのうち新しい方
		const Json* declined = nullptr;
		for (; at < rows.size() && rows[at].at("site_id") == first.at("site_id") && rows[at].at("kind") == first.at("kind") && rows[at].at("name") == first.at("name"); ++at) {
			const bool refusal = rows[at].at("decision") == Json("declined");
			if (refusal && !declined) declined = &rows[at];
			if (!refusal && !placed) placed = &rows[at];
		}
		const bool installed = placed && placed->at("decision") == Json("installed");
		const char* state = "declined";
		if (installed) state = first.at("gone") == 1 ? "orphaned" : placed->at("version") == first.at("latest_version") ? "current" : "outdated";
		else if (placed && (!declined || declined->at("decided_at") < placed->at("decided_at"))) state = "removed";
		const auto from = [](const Json* row, const char* column) { return row ? row->at(column) : Json(nullptr); };
		out.push_back(Json{{"site_id", first.at("site_id")}, {"kind", first.at("kind")}, {"name", first.at("name")}, {"latest_version", first.at("latest_version")},
			{"state", state}, {"installed_version", from(installed ? placed : nullptr, "version")}, {"installed_at", from(installed ? placed : nullptr, "decided_at")},
			{"declined_version", from(declined, "version")}, {"declined_reason", from(declined, "reason")}, {"declined_at", from(declined, "decided_at")}});
	}
	return out;
}

} // namespace concordia::dictionary
