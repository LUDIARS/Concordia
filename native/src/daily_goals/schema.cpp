// Domain: daily-goal-run
// デイリーゴールの表 (TS 版 src/db/first-use-tables-migration.ts と src/daily-goal-run/*-repository.ts)。
#include "daily_goals/store.hpp"

#include <algorithm>
#include <array>

namespace concordia::daily_goals {

namespace {

constexpr const char* kTables = R"sql(
CREATE TABLE IF NOT EXISTS daily_goals (
	id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, repo_path TEXT NOT NULL, goal_text TEXT NOT NULL,
	acceptance TEXT NOT NULL, actio_task_ids TEXT NOT NULL, permissions TEXT NOT NULL, confirmed_by TEXT NOT NULL,
	confirmed_at INTEGER NOT NULL, status TEXT NOT NULL DEFAULT 'confirmed', session_id TEXT, run_id TEXT,
	launch_state TEXT NOT NULL DEFAULT 'none', launched_at INTEGER, launch_error TEXT, next_launch_at INTEGER,
	stop_reason TEXT, stopped_by TEXT, remaining TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS daily_goal_checkpoints (
	id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, evidence TEXT NOT NULL,
	progress INTEGER NOT NULL DEFAULT 0, report TEXT, decision TEXT NOT NULL DEFAULT 'pending'
);
CREATE TABLE IF NOT EXISTS daily_goal_timeline (
	id INTEGER PRIMARY KEY AUTOINCREMENT, goal_id TEXT NOT NULL, at INTEGER NOT NULL, text TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS daily_goal_cards (
	id TEXT PRIMARY KEY, kind TEXT NOT NULL, ref_id TEXT NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
	delivered_revision INTEGER NOT NULL DEFAULT 0, channel_id TEXT, message_id TEXT, intent INTEGER NOT NULL DEFAULT 0,
	delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS daily_goal_candidates (
	id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, content TEXT NOT NULL, created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS daily_goal_drafts (
	id TEXT PRIMARY KEY, business_date TEXT NOT NULL, source_message_id TEXT NOT NULL UNIQUE, author_user_id TEXT NOT NULL,
	guild_id TEXT NOT NULL, channel_id TEXT NOT NULL, thread_id TEXT, text_parts TEXT NOT NULL, extracted TEXT,
	missing TEXT NOT NULL DEFAULT '[]', status TEXT NOT NULL DEFAULT 'open', goal_id TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS daily_goal_days (
	business_date TEXT PRIMARY KEY, no_goal_by TEXT, no_goal_at INTEGER, reminder_state TEXT NOT NULL DEFAULT 'none',
	reminder_message_id TEXT, summary_title TEXT, summary_markdown TEXT, close_state TEXT NOT NULL DEFAULT 'none',
	diary_state TEXT NOT NULL DEFAULT 'none', note_state TEXT NOT NULL DEFAULT 'none', diary_url TEXT, note_id TEXT, note_url TEXT,
	error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS daily_goal_alerts (
	id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, verdict TEXT NOT NULL,
	text TEXT NOT NULL, mention_user_id TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'pending', intent INTEGER NOT NULL DEFAULT 0,
	message_id TEXT, last_error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS daily_goal_judgings (
	goal_id TEXT PRIMARY KEY, at INTEGER NOT NULL, evidence TEXT
);
CREATE TABLE IF NOT EXISTS daily_goal_readings (
	draft_id TEXT PRIMARY KEY, message_id TEXT NOT NULL, channel_id TEXT NOT NULL, parent_id TEXT, received_at INTEGER NOT NULL
);)sql";

struct Added {
	const char* table;
	const char* column;
	const char* type;
};
//表を作った後に TS 版が足した列
constexpr std::array<Added, 5> kAdded = {{
	{"daily_goals", "source_message_id", "TEXT"},
	{"daily_goals", "acceptance_progress", "TEXT"},
	{"daily_goals", "alert_streak_since", "INTEGER"},
	{"daily_goals", "alert_count", "INTEGER NOT NULL DEFAULT 0"},
	{"daily_goal_checkpoints", "judgment", "TEXT"},
}};

constexpr const char* kIndexes = R"sql(
CREATE INDEX IF NOT EXISTS daily_goals_date ON daily_goals(date);
CREATE INDEX IF NOT EXISTS daily_goals_status ON daily_goals(status);
CREATE UNIQUE INDEX IF NOT EXISTS daily_goals_source_message ON daily_goals(source_message_id) WHERE source_message_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS daily_goal_checkpoints_goal ON daily_goal_checkpoints(goal_id, at);
CREATE INDEX IF NOT EXISTS daily_goal_timeline_goal ON daily_goal_timeline(goal_id, id);
CREATE INDEX IF NOT EXISTS daily_goal_drafts_date ON daily_goal_drafts(business_date, status);
CREATE INDEX IF NOT EXISTS daily_goal_drafts_thread ON daily_goal_drafts(thread_id);
CREATE INDEX IF NOT EXISTS daily_goal_alerts_goal ON daily_goal_alerts(goal_id, at);)sql";

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	db.exec(kTables);
	for (const auto& [table, column, type] : kAdded) {
		const auto columns = db.table_columns(table);
		if (std::find(columns.begin(), columns.end(), column) == columns.end()) db.exec(std::string("ALTER TABLE ") + table + " ADD COLUMN " + column + " " + type);
	}
	db.exec(kIndexes);
	tx.commit();
}

std::vector<std::string> integer_columns() {
	return {"confirmed_at", "created_at", "updated_at", "alert_streak_since", "alert_count", "at", "progress", "revision", "delivered_revision", "intent", "next_attempt_at", "no_goal_at", "received_at"};
}

} // namespace concordia::daily_goals
