// Domain: governance
#include "org/store.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>

namespace concordia::org {

namespace {

struct Table {
	const char* name;
	const char* ddl;
};

//TS 版の移行を全部当てた後の形 (parity/tools/org_registry.mjs が列を書き出し、テストで照らす)
constexpr std::array<Table, 15> kTables = {{
	{"teams", "CREATE TABLE teams(id TEXT PRIMARY KEY,name TEXT NOT NULL,slug TEXT NOT NULL UNIQUE,settings_json TEXT NOT NULL DEFAULT '{}',"
			  "rules_text TEXT NOT NULL DEFAULT '',discord_category_id TEXT,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,suspended_at INTEGER,"
			  "subsidiary_id TEXT,department_id TEXT);CREATE INDEX idx_teams_subsidiary_name ON teams(subsidiary_id, name)"},
	{"team_repos", "CREATE TABLE team_repos(team_id TEXT NOT NULL,repo_origin TEXT NOT NULL,PRIMARY KEY(team_id,repo_origin));"
				   "CREATE INDEX idx_team_repos_origin ON team_repos(repo_origin)"},
	{"departments", "CREATE TABLE departments(id TEXT PRIMARY KEY,subsidiary_id TEXT,name TEXT NOT NULL,slug TEXT NOT NULL,description TEXT NOT NULL DEFAULT '',"
					"settings_json TEXT NOT NULL DEFAULT '{}',rules_text TEXT NOT NULL DEFAULT '',sort_order INTEGER NOT NULL DEFAULT 0,use_case_id TEXT,"
					"is_default INTEGER NOT NULL DEFAULT 0,discord_forum_id TEXT,archived_at INTEGER,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL);"
					"CREATE UNIQUE INDEX idx_departments_org_slug ON departments(COALESCE(subsidiary_id, ''), slug);"
					"CREATE UNIQUE INDEX idx_departments_org_default ON departments(COALESCE(subsidiary_id, '')) WHERE is_default = 1;"
					"CREATE INDEX idx_departments_org_order ON departments(subsidiary_id, archived_at, sort_order);"
					"CREATE INDEX idx_departments_forum ON departments(discord_forum_id)"},
	{"requester_profiles", "CREATE TABLE requester_profiles(id TEXT PRIMARY KEY,subsidiary_id TEXT,platform TEXT NOT NULL,platform_user_id TEXT NOT NULL,"
						   "display_name TEXT NOT NULL DEFAULT '',skill_level TEXT NOT NULL DEFAULT '',activities TEXT NOT NULL DEFAULT '',notes TEXT NOT NULL DEFAULT '',"
						   "created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,role_title TEXT NOT NULL DEFAULT '',github_url TEXT NOT NULL DEFAULT '',"
						   "portfolio_url TEXT NOT NULL DEFAULT '',assessed_level TEXT NOT NULL DEFAULT '',assessment_strengths TEXT NOT NULL DEFAULT '',"
						   "assessment_concerns TEXT NOT NULL DEFAULT '',assessment_ai_assistance TEXT NOT NULL DEFAULT '',assessment_basis TEXT NOT NULL DEFAULT '',"
						   "assessment_source TEXT NOT NULL DEFAULT '',assessed_at INTEGER);"
						   "CREATE UNIQUE INDEX idx_requester_profiles_identity ON requester_profiles(COALESCE(subsidiary_id, ''), platform, platform_user_id)"},
	{"subsidiaries", "CREATE TABLE subsidiaries(id TEXT PRIMARY KEY,name TEXT NOT NULL UNIQUE,display_name TEXT NOT NULL DEFAULT '',description TEXT NOT NULL DEFAULT '',"
					 "platform TEXT NOT NULL DEFAULT 'discord',enabled INTEGER NOT NULL DEFAULT 0,guild_id TEXT,application_id TEXT,channel_id TEXT,bot_token_enc TEXT,"
					 "app_token_enc TEXT,guard_model TEXT NOT NULL DEFAULT 'sonnet',guard_scope TEXT NOT NULL DEFAULT '',home_cwd TEXT,created_at INTEGER NOT NULL,"
					 "updated_at INTEGER NOT NULL,mode TEXT NOT NULL DEFAULT 'subsidiary',default_team_id TEXT);"
					 "CREATE INDEX idx_subsidiaries_default_team ON subsidiaries(default_team_id)"},
	{"subsidiary_projects", "CREATE TABLE subsidiary_projects(subsidiary_id TEXT NOT NULL,project TEXT NOT NULL COLLATE NOCASE,PRIMARY KEY(subsidiary_id, project));"
							"CREATE INDEX idx_subsidiary_projects_project ON subsidiary_projects(project)"},
	{"subsidiary_deploy_notify", "CREATE TABLE subsidiary_deploy_notify(subsidiary_id TEXT NOT NULL REFERENCES subsidiaries(id) ON DELETE CASCADE,"
								 "kind TEXT NOT NULL CHECK (kind IN ('discord', 'slack', 'subsidiary-channel')),target TEXT NOT NULL DEFAULT '',"
								 "enabled INTEGER NOT NULL DEFAULT 1 CHECK (enabled IN (0, 1)),PRIMARY KEY (subsidiary_id, kind, target))"},
	{"subsidiary_deploy_projects", "CREATE TABLE subsidiary_deploy_projects(subsidiary_id TEXT NOT NULL REFERENCES subsidiaries(id) ON DELETE CASCADE,"
								   "project TEXT NOT NULL COLLATE NOCASE,PRIMARY KEY (subsidiary_id, project));"
								   "CREATE INDEX idx_subsidiary_deploy_projects_project ON subsidiary_deploy_projects(project)"},
	{"subsidiary_locks", "CREATE TABLE subsidiary_locks(id INTEGER PRIMARY KEY AUTOINCREMENT,subsidiary_id TEXT NOT NULL,platform TEXT NOT NULL,"
						 "platform_user_id TEXT NOT NULL,user_label TEXT NOT NULL DEFAULT '',reason TEXT NOT NULL DEFAULT '',locked_at INTEGER NOT NULL,"
						 "UNIQUE (subsidiary_id, platform, platform_user_id));"
						 "CREATE INDEX idx_subsidiary_locks_lookup ON subsidiary_locks(subsidiary_id, platform, platform_user_id)"},
	{"subsidiary_requests", "CREATE TABLE subsidiary_requests(id TEXT PRIMARY KEY,subsidiary_id TEXT NOT NULL,platform TEXT NOT NULL,platform_user_id TEXT NOT NULL,"
							"user_label TEXT NOT NULL DEFAULT '',instruction TEXT NOT NULL,decision TEXT NOT NULL,reason TEXT NOT NULL DEFAULT '',"
							"violations_json TEXT NOT NULL DEFAULT '[]',matched_call_name TEXT,locked INTEGER NOT NULL DEFAULT 0,run_id TEXT,"
							"guard_model TEXT NOT NULL DEFAULT '',guard_raw TEXT NOT NULL DEFAULT '',created_at INTEGER NOT NULL);"
							"CREATE INDEX idx_subsidiary_requests_sub ON subsidiary_requests(subsidiary_id, created_at DESC)"},
	//チームの Discord の機能 (計画の決定 61)
	{"team_surfaces", "CREATE TABLE team_surfaces(team_id TEXT NOT NULL,surface TEXT NOT NULL,channel_id TEXT NOT NULL,PRIMARY KEY(team_id,surface))"},
	{"team_audit_posts", "CREATE TABLE team_audit_posts(dedupe_key TEXT PRIMARY KEY,team_id TEXT NOT NULL,posted_at INTEGER NOT NULL)"},
	{"team_role_assignment_audits", "CREATE TABLE team_role_assignment_audits(id TEXT PRIMARY KEY,team_id TEXT NOT NULL,guild_id TEXT NOT NULL,actor TEXT NOT NULL,"
									"role_id TEXT,action TEXT NOT NULL,dry_run INTEGER NOT NULL,error TEXT,created_at INTEGER NOT NULL)"},
	{"team_role_assignment_outcomes", "CREATE TABLE team_role_assignment_outcomes(audit_id TEXT NOT NULL REFERENCES team_role_assignment_audits(id),"
									  "discord_user_id TEXT NOT NULL,status TEXT NOT NULL,reason TEXT,PRIMARY KEY(audit_id, discord_user_id))"},
	{"team_goal_announcements", "CREATE TABLE team_goal_announcements(guild_id TEXT NOT NULL,team_id TEXT NOT NULL,request_key TEXT NOT NULL,fingerprint TEXT NOT NULL,"
								"message_id TEXT,PRIMARY KEY (guild_id, team_id, request_key))"},
}};

bool contains(const std::vector<std::string>& list, const std::string& value) { return std::find(list.begin(), list.end(), value) != list.end(); }

//DDL の列の名前 (使い捨ての DB に作って読む)
std::vector<std::string> wanted_columns(const char* name, const char* ddl) {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto scratch = lapilli::sqlite::Database::open(":memory:", options);
	scratch.exec(ddl);
	return scratch.table_columns(name);
}

lapilli::sqlite::Statement bound(lapilli::sqlite::Database& db, const std::string& sql, const std::vector<Json>& params) {
	auto stmt = db.prepare(sql);
	int index = 0;
	for (const auto& value : params) {
		++index;
		if (value.is_null()) stmt.bind_null(index);
		else if (value.is_number_integer()) stmt.bind_int64(index, value.get<std::int64_t>());
		else if (value.is_number_float()) stmt.bind_double(index, value.get<double>());
		else if (value.is_string()) stmt.bind_text(index, value.get_ref<const std::string&>());
		else throw std::invalid_argument("org store: unsupported parameter type");
	}
	return stmt;
}

Json row_json(const lapilli::sqlite::Statement& stmt, const std::vector<std::string>& integers, const std::vector<std::string>& more) {
	Json row = Json::object();
	for (int i = 0; i < stmt.column_count(); ++i) {
		const auto name = stmt.column_name(i);
		if (stmt.column_is_null(i)) row[name] = nullptr;
		else if (contains(integers, name) || contains(more, name)) row[name] = stmt.column_int64(i);
		else if (name == "poison_score" || name == "growth_score") row[name] = stmt.column_double(i);	//小数の列は skill_snapshots のこの 2 つだけ
		else row[name] = stmt.column_text(i);
	}
	return row;
}

} // namespace

const std::vector<std::string>& integer_columns() {
	static const std::vector<std::string> columns = {"created_at", "updated_at", "suspended_at", "archived_at", "sort_order", "is_default", "enabled",
	"locked", "locked_at", "assessed_at", "posted_at", "dry_run", "n"};
	return columns;
}

bool has_table(lapilli::sqlite::Database& db, const std::string& table) { return !db.table_columns(table).empty(); }

void ensure_table(lapilli::sqlite::Database& db, const char* name, const char* ddl) {
	const auto columns = db.table_columns(name);
	if (columns.empty()) {
		lapilli::sqlite::Transaction tx(db);
		db.exec(ddl);
		tx.commit();
		return;
	}
	for (const auto& wanted : wanted_columns(name, ddl)) {
		if (std::find(columns.begin(), columns.end(), wanted) == columns.end()) {
			throw std::runtime_error(std::string("table ") + name + " has no column " + wanted + " (run the TypeScript migrations first)");
		}
	}
}

void ensure_schema(lapilli::sqlite::Database& db) {
	for (const auto& table : kTables) ensure_table(db, table.name, table.ddl);
}

std::vector<Json> Tx::query(const std::string& sql, const std::vector<Json>& params, const std::vector<std::string>& integers) {
	std::vector<Json> rows;
	auto stmt = bound(db_, sql, params);
	stmt.for_each([&](const lapilli::sqlite::Statement& row) { rows.push_back(row_json(row, integers_, integers)); });
	return rows;
}

std::optional<Json> Tx::first(const std::string& sql, const std::vector<Json>& params, const std::vector<std::string>& integers) {
	auto stmt = bound(db_, sql, params);
	return stmt.first([&](const lapilli::sqlite::Statement& row) { return row_json(row, integers_, integers); });
}

std::int64_t Tx::exec(const std::string& sql, const std::vector<Json>& params) { return bound(db_, sql, params).run().changes; }

std::optional<std::string> text_of(const Json& row, const char* column) {
	const auto it = row.find(column);
	if (it == row.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

std::string Clock::id(const std::string& prefix) const {
	auto uuid = new_uuid();
	std::erase(uuid, '-');
	return prefix + uuid;
}

} // namespace concordia::org
