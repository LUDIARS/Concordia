// Domain: org-dictionary
#include "dictionary/rules.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace concordia::dictionary {

namespace {

using org::Store;
using org::Tx;

//版付きで書ける列 (この順で SQL に並べる)
constexpr std::array kEditable = {"description", "trigger_type", "tick_sec", "event_kind", "conditions", "instructions", "target", "cooldown_sec",
	"config_version", "execution_mode", "action_config", "subsidiary_id"};

//TS 版の既定 (CONCORDIA_RULES_LOG_RETENTION_DAYS) と同じ。書くたびに古い分を消す
constexpr std::int64_t kLogDays = 7;

struct Table {
	const char* name;
	const char* ddl;
};

//TS 版の移行を全部当てた後の形 (列は parity/tools/dictionary.mjs の期待値と照らす)
constexpr std::array<Table, 4> kTables = {{
	{"harness_rules", "CREATE TABLE harness_rules(id TEXT PRIMARY KEY,kind TEXT NOT NULL,title TEXT NOT NULL DEFAULT '',description TEXT NOT NULL,"
					  "enabled INTEGER NOT NULL DEFAULT 1,builtin INTEGER NOT NULL DEFAULT 0,sort_order INTEGER NOT NULL DEFAULT 0,created_at INTEGER NOT NULL,"
					  "updated_at INTEGER NOT NULL,team_id TEXT,department_id TEXT);CREATE INDEX idx_harness_rules_order ON harness_rules(enabled, sort_order)"},
	{"rules", "CREATE TABLE rules(id TEXT PRIMARY KEY,description TEXT,trigger_type TEXT NOT NULL,tick_sec INTEGER,event_kind TEXT,"
			  "conditions TEXT NOT NULL DEFAULT '[]',instructions TEXT NOT NULL,target TEXT,cooldown_sec INTEGER NOT NULL DEFAULT 60,last_fired_at INTEGER,"
			  "enabled INTEGER NOT NULL DEFAULT 1,added_at INTEGER NOT NULL,added_by TEXT NOT NULL DEFAULT 'system',removed_at INTEGER,removed_by TEXT,"
			  "removed_reason TEXT,config_version INTEGER NOT NULL DEFAULT 1,revision INTEGER NOT NULL DEFAULT 1,"
			  "execution_mode TEXT NOT NULL DEFAULT 'legacy-observe',action_config TEXT,next_due_at INTEGER,last_attempt_at INTEGER,last_posted_at INTEGER,"
			  "subsidiary_id TEXT);CREATE INDEX idx_rules_enabled ON rules(enabled, trigger_type)"},
	{"rules_log", "CREATE TABLE rules_log(id INTEGER PRIMARY KEY AUTOINCREMENT,ts INTEGER NOT NULL,rule_id TEXT,action TEXT NOT NULL,detail TEXT,actor TEXT);"
				  "CREATE INDEX idx_rules_log_ts ON rules_log(ts DESC);CREATE INDEX idx_rules_log_rule ON rules_log(rule_id, ts DESC)"},
	{"rule_versions", "CREATE TABLE rule_versions(id INTEGER PRIMARY KEY AUTOINCREMENT,rule_id TEXT NOT NULL,revision INTEGER NOT NULL,snapshot TEXT NOT NULL,"
					  "actor TEXT NOT NULL,note TEXT,created_at INTEGER NOT NULL,UNIQUE(rule_id, revision))"},
}};

const Json& at_or_null(const Json& object, const char* key) {
	static const Json kNull = nullptr;
	const auto it = object.find(key);
	return it == object.end() ? kNull : *it;
}

std::vector<std::string> separated(const std::string& head, const std::vector<std::string>& tails) {
	std::vector<std::string> out;
	for (const char* gap : {"", "-", "_", " "}) {
		for (const auto& tail : tails) out.push_back(head + gap + tail);
	}
	return out;
}

//TS 版 FORBIDDEN_RULE_PATTERNS。どれも決まった言葉の組なので、小文字にした本文の部分一致で同じ判定になる
const std::vector<std::pair<std::vector<std::string>, std::string>>& forbidden() {
	static const auto kForbidden = [] {
		auto progress = separated("progress", {"check", "ping"});
		for (const char* word : {"進捗どう", "進捗確認", "進捗聞", "進捗を聞", "進捗ping"}) progress.emplace_back(word);
		auto chat = separated("general", {"chitchat"});
		for (const auto& talk : separated("small", {"talk"})) {
			for (auto& phrase : separated(talk, {"random"})) chat.push_back(std::move(phrase));
		}
		chat.emplace_back("汎用雑談");
		return std::vector<std::pair<std::vector<std::string>, std::string>>{
			{{"無音", "沈黙", "silence", "quiet"}, "無音 / 沈黙確認系 rule は禁止 (event log で見える、 冗長)"},
			{std::move(progress), "進捗確認系 rule は禁止 (/v1/stat poll で完結)"},
			{std::move(chat), "ロール無関係な汎用雑談 rule は禁止 (セッションの役割に紐づけること)"},
		};
	}();
	return kForbidden;
}

std::optional<std::string> review_trigger(const Json& rule) {
	const auto trigger = org::text_of(rule, "trigger_type").value_or("");
	if (trigger == "tick") {
		const auto& tick = at_or_null(rule, "tick_sec");
		if (!tick.is_number_integer()) return "trigger_type=tick には tick_sec が必須";
		const auto seconds = tick.get<std::int64_t>();
		if (seconds < 5 || seconds > 86400) return "tick_sec は 5〜86400 の範囲 (got " + std::to_string(seconds) + ")";
		return std::nullopt;
	}
	if (trigger != "event") return "未知の trigger_type: " + trigger;
	const auto kind = org::text_of(rule, "event_kind").value_or("");
	if (kind.empty()) return "trigger_type=event には event_kind が必須";
	const auto& kinds = known_event_kinds();
	if (std::find(kinds.begin(), kinds.end(), kind) == kinds.end()) return "未知の event_kind: " + kind;
	return std::nullopt;
}

//版として残す定義。鍵の順は TS 版 snapshotOf
std::string snapshot_of(const Json& rule) {
	Json out = Json::object();
	for (const char* key : {"description", "trigger_type", "tick_sec", "event_kind", "conditions", "instructions", "target", "cooldown_sec", "enabled",
			 "config_version", "execution_mode", "action_config"}) {
		out[key] = rule.at(key);
	}
	return lapilli::json::stringify(out);
}

void record_version(Tx& tx, std::int64_t now_sec, const Json& rule, const std::string& note) {
	tx.exec("INSERT INTO rule_versions(rule_id, revision, snapshot, actor, note, created_at) VALUES (?, ?, ?, 'human', ?, ?) ON CONFLICT(rule_id, revision) DO NOTHING",
		{rule.at("id"), rule.at("revision"), snapshot_of(rule), note, now_sec});
}

std::optional<Json> rule_row(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM rules WHERE id = ?", {id}); }

} // namespace

void ensure_rules_schema(lapilli::sqlite::Database& db) {
	for (const auto& table : kTables) org::ensure_table(db, table.name, table.ddl);
}

std::vector<std::string> integer_columns() {
	return {"enabled", "builtin", "sort_order", "created_at", "updated_at", "tick_sec", "cooldown_sec", "last_fired_at", "added_at", "removed_at",
		"config_version", "revision", "next_due_at", "last_attempt_at", "last_posted_at", "ts", "size_bytes", "line_count", "section_count"};
}

// ---- 共通ルール ----

std::vector<Json> list_policies(Store& store, const PolicyQuery& query) {
	std::vector<std::string> where;
	std::vector<Json> params;
	if (!query.include_disabled) where.emplace_back("enabled = 1");
	if (query.team_id) {
		where.emplace_back("(team_id IS NULL OR team_id = ?)");
		params.emplace_back(*query.team_id);
	}
	if (query.department_id) {
		where.emplace_back("(department_id IS NULL OR department_id = ?)");
		params.emplace_back(*query.department_id);
	} else if (!query.all_scopes) {
		where.emplace_back("department_id IS NULL");
	}
	const auto sql = "SELECT * FROM harness_rules " + (where.empty() ? std::string() : "WHERE " + lapilli::text::js_join(where, " AND ")) + " ORDER BY sort_order ASC, created_at ASC";
	return store.read([&](Tx& tx) { return tx.query(sql, params); });
}

std::optional<Json> find_policy(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return tx.first("SELECT * FROM harness_rules WHERE id = ?", {id}); });
}

Json create_policy(Store& store, const org::Clock& clock, const Json& input) {
	const auto id = clock.new_uuid();
	const auto now = clock.now_ms();
	return store.write([&](Tx& tx) {
		tx.exec("INSERT INTO harness_rules(id, kind, title, description, enabled, builtin, sort_order, created_at, updated_at, team_id, department_id)"
				" VALUES (?, ?, ?, ?, ?, 0, ?, ?, ?, ?, ?)",
			{id, input.at("kind"), input.value("title", std::string()), input.at("description"), input.value("enabled", true) ? 1 : 0,
				input.value("sort_order", std::int64_t{0}), now, now, at_or_null(input, "team_id"), at_or_null(input, "department_id")});
		return tx.first("SELECT * FROM harness_rules WHERE id = ?", {id}).value();
	});
}

Json update_policy(Store& store, const org::Clock& clock, const Json& current, const Json& patch) {
	const auto value = [&](const char* key) { return patch.contains(key) ? patch.at(key) : current.at(key); };
	const auto enabled = patch.contains("enabled") ? Json(patch.at("enabled").get<bool>() ? 1 : 0) : current.at("enabled");
	return store.write([&](Tx& tx) {
		tx.exec("UPDATE harness_rules SET kind = ?, title = ?, description = ?, enabled = ?, sort_order = ?, updated_at = ? WHERE id = ?",
			{value("kind"), value("title"), value("description"), enabled, value("sort_order"), clock.now_ms(), current.at("id")});
		//間に消されていれば null
		return tx.first("SELECT * FROM harness_rules WHERE id = ?", {current.at("id")}).value_or(Json(nullptr));
	});
}

std::optional<std::string> remove_policy(Store& store, const std::string& id) {
	return store.write([&](Tx& tx) -> std::optional<std::string> {
		const auto row = tx.first("SELECT builtin FROM harness_rules WHERE id = ?", {id});
		if (!row) return "not_found";
		if (row->at("builtin") == 1) return "builtin_cannot_delete";
		tx.exec("DELETE FROM harness_rules WHERE id = ?", {id});
		return std::nullopt;
	});
}

// ---- 運用ルール ----

const std::vector<std::string>& known_event_kinds() {
	static const std::vector<std::string> kKinds = {"*", "session.started", "session.ended", "session.lost", "session.event", "chat.posted", "task.enqueued",
		"skill.snapshot", "report.generated", "rule.changed", "service.event"};
	return kKinds;
}

std::optional<std::string> review_rule(const Json& rule) {
	const auto text = lapilli::text::ascii_lower(rule.at("id").get<std::string>() + "\n" + org::text_of(rule, "description").value_or("") + "\n" +
		rule.at("instructions").get<std::string>());
	for (const auto& [words, reason] : forbidden()) {
		if (std::any_of(words.begin(), words.end(), [&](const std::string& word) { return text.find(word) != std::string::npos; })) return reason;
	}
	if (auto reason = review_trigger(rule)) return reason;
	static const std::vector<std::string> kChannels = {"chitchat", "consultation", "報告", "ぼやき", "system", "genius"};
	const auto target = org::text_of(rule, "target").value_or("");
	if (!target.empty() && std::find(kChannels.begin(), kChannels.end(), target) == kChannels.end()) {
		return "target は channel 名であること (" + lapilli::text::js_join(kChannels, "/") + "); got " + target;
	}
	const auto cooldown = rule.at("cooldown_sec").get<std::int64_t>();
	if (cooldown < 0 || cooldown > 86400) return "cooldown_sec は 0〜86400 の範囲 (got " + std::to_string(cooldown) + ")";
	const auto conditions = lapilli::json::try_parse(rule.at("conditions").get<std::string>());
	if (!conditions) return "conditions が JSON として読めない";
	if (!conditions->is_array()) return "conditions は配列であること";
	//巡回の設定 (config_version=2) は C++ 版では書けないので、残りは旧い形の整合だけ
	if (rule.at("config_version") != 1) return "未知の config_version: " + lapilli::json::stringify(rule.at("config_version"));
	if (rule.at("execution_mode") != Json("legacy-observe")) return "config_version=1 は legacy-observe のみ";
	if (!rule.at("action_config").is_null()) return "config_version=1 に action_config は置けない";
	return std::nullopt;
}

std::vector<Json> list_rules(Store& store, const RuleQuery& query) {
	std::string where;
	std::vector<Json> params;
	if (query.head_office) where = "WHERE subsidiary_id IS NULL";
	if (query.subsidiary_id) {
		where = "WHERE subsidiary_id = ?";
		params.emplace_back(*query.subsidiary_id);
	}
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM rules " + where + " ORDER BY added_at DESC", params); });
}

std::optional<Json> find_rule(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return rule_row(tx, id); });
}

Json insert_rule(Store& store, std::int64_t now_sec, const Json& rule, bool enabled) {
	const auto id = rule.at("id").get<std::string>();
	return store.write([&](Tx& tx) {
		std::string columns = "id, enabled, added_at, added_by";
		std::string marks = "?, ?, ?, 'human'";
		std::vector<Json> params = {id, enabled ? 1 : 0, now_sec};
		for (const char* key : kEditable) {
			columns += std::string(", ") + key;
			marks += ", ?";
			params.push_back(rule.at(key));
		}
		tx.exec("INSERT INTO rules(" + columns + ") VALUES (" + marks + ") ON CONFLICT(id) DO NOTHING", params);
		auto row = rule_row(tx, id).value();
		record_version(tx, now_sec, row, "created");
		return row;
	});
}

std::optional<Json> revise_rule(Store& store, std::int64_t now_sec, const std::string& id, std::int64_t expected, const Json& rule, const std::string& note) {
	return store.write([&](Tx& tx) -> std::optional<Json> {
		std::string sets = "revision = revision + 1, next_due_at = NULL";
		std::vector<Json> params;
		for (const char* key : kEditable) {
			if (!rule.contains(key)) continue;	//前の版には持ち主が無い (今のまま)
			sets += std::string(", ") + key + " = ?";
			params.push_back(rule.at(key));
		}
		params.emplace_back(id);
		params.emplace_back(expected);
		if (tx.exec("UPDATE rules SET " + sets + " WHERE id = ? AND revision = ? AND removed_at IS NULL", params) == 0) return std::nullopt;
		auto row = rule_row(tx, id);
		record_version(tx, now_sec, *row, note);
		return row;
	});
}

Json set_rule_enabled(Store& store, std::int64_t now_sec, const Json& current, bool enabled) {
	const auto id = current.at("id").get<std::string>();
	const bool versioned = current.at("config_version") == 2;
	return store.write([&](Tx& tx) {
		tx.exec(std::string("UPDATE rules SET enabled = ?") + (versioned ? ", revision = revision + 1" : "") + (enabled ? ", next_due_at = NULL" : "") + " WHERE id = ?",
			{enabled ? 1 : 0, id});
		auto row = rule_row(tx, id).value();
		if (versioned) record_version(tx, now_sec, row, enabled ? "enabled" : "disabled");
		return row;
	});
}

bool remove_rule(Store& store, std::int64_t now_sec, const std::string& id, const std::optional<std::string>& reason) {
	return store.write([&](Tx& tx) {
		return tx.exec("UPDATE rules SET enabled = 0, removed_at = ?, removed_by = 'human', removed_reason = ? WHERE id = ?", {now_sec, org::or_null(reason), id}) > 0;
	});
}

void log_rule(Store& store, std::int64_t now_sec, const std::string& id, std::string_view action, const std::optional<std::string>& detail) {
	store.write([&](Tx& tx) {
		tx.exec("DELETE FROM rules_log WHERE ts < ?", {now_sec - kLogDays * 86400});
		return tx.exec("INSERT INTO rules_log(ts, rule_id, action, detail, actor) VALUES (?, ?, ?, ?, 'human')", {now_sec, id, std::string(action), org::or_null(detail)});
	});
}

std::vector<Json> rule_logs(Store& store, std::int64_t limit) {
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM rules_log ORDER BY ts DESC LIMIT ?", {limit}, {"id"}); });
}

std::vector<Json> rule_versions(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM rule_versions WHERE rule_id = ? ORDER BY revision DESC LIMIT 50", {id}, {"id"}); });
}

std::optional<Json> rule_version(Store& store, const std::string& id, std::int64_t revision) {
	return store.read([&](Tx& tx) { return tx.first("SELECT * FROM rule_versions WHERE rule_id = ? AND revision = ?", {id, revision}, {"id"}); });
}

} // namespace concordia::dictionary
