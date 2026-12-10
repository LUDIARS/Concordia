import type Database from "better-sqlite3";

import type { NumberedMigration } from "./migrator.js";

/**
 * 初回の利用で作っていた表を migration にする (移行の C-7、 spec/design/db-port.md §15.7)。
 *
 * 前は各 repo が最初の読み書きの前に `CREATE TABLE IF NOT EXISTS` を流していた (`lazySchema` など)。 Postgres の
 * baseline はこの台帳の最新のスキーマから作るので、 その表もここで台帳に載せる。
 *
 * - 表は前に初回の利用で作っていた形の最新 (後から `ALTER TABLE … ADD COLUMN` で足した列を含む)。 既に初回の利用で
 *   作られた表は `IF NOT EXISTS` でそのまま残し、 後から足した列が無ければ足す (前の repo と同じ順番・同じ定義)。
 * - 索引も前と同じ名前・同じ定義を `IF NOT EXISTS` で作る。
 * - 値には触れない。
 *
 * ここに書いた SQL は凍結する (版を当てた DB の台帳の checksum と結ぶ)。 表の形を変えるときは新しい版を足す。
 */
const TABLES: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS auto_loop_projects (code TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_categories (label TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_modes (mode TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_days (date TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_tasks (
        reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL,
        clarification TEXT, category TEXT
      , stopSessionId TEXT)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_activity (
        date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, title TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY (date, reference, phase)
      )`,
  `CREATE TABLE IF NOT EXISTS auto_loop_delivery (
        key TEXT PRIMARY KEY, channelId TEXT NOT NULL, startedAt INTEGER NOT NULL, messageId TEXT
      )`,
  `CREATE TABLE IF NOT EXISTS auto_loop_stall_observations (
        runId TEXT PRIMARY KEY, fingerprint TEXT NOT NULL, changedAt INTEGER NOT NULL
      )`,
  `CREATE TABLE IF NOT EXISTS chore_runs (
      id TEXT PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, prompt TEXT NOT NULL,
      provider TEXT NOT NULL, status TEXT NOT NULL, cwd TEXT NOT NULL,
      output TEXT NOT NULL DEFAULT '', error TEXT, spawn_id TEXT,
      created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
      revision INTEGER NOT NULL DEFAULT 1, delivered_revision INTEGER NOT NULL DEFAULT 0,
      discord_message_id TEXT
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goal_alerts (
      id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, verdict TEXT NOT NULL,
      text TEXT NOT NULL, mention_user_id TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'pending', intent INTEGER NOT NULL DEFAULT 0,
      message_id TEXT, last_error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goal_days (
      business_date TEXT PRIMARY KEY, no_goal_by TEXT, no_goal_at INTEGER, reminder_state TEXT NOT NULL DEFAULT 'none',
      reminder_message_id TEXT, summary_title TEXT, summary_markdown TEXT, close_state TEXT NOT NULL DEFAULT 'none',
      diary_state TEXT NOT NULL DEFAULT 'none', note_state TEXT NOT NULL DEFAULT 'none', diary_url TEXT, note_id TEXT, note_url TEXT,
      error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goal_drafts (
      id TEXT PRIMARY KEY, business_date TEXT NOT NULL, source_message_id TEXT NOT NULL UNIQUE, author_user_id TEXT NOT NULL,
      guild_id TEXT NOT NULL, channel_id TEXT NOT NULL, thread_id TEXT, text_parts TEXT NOT NULL, extracted TEXT,
      missing TEXT NOT NULL DEFAULT '[]', status TEXT NOT NULL DEFAULT 'open', goal_id TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goals (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, repo_path TEXT NOT NULL, goal_text TEXT NOT NULL,
      acceptance TEXT NOT NULL, actio_task_ids TEXT NOT NULL, permissions TEXT NOT NULL, confirmed_by TEXT NOT NULL,
      confirmed_at INTEGER NOT NULL, status TEXT NOT NULL DEFAULT 'confirmed', session_id TEXT, run_id TEXT,
      launch_state TEXT NOT NULL DEFAULT 'none', launched_at INTEGER, launch_error TEXT, next_launch_at INTEGER,
      stop_reason TEXT, stopped_by TEXT, remaining TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
    , source_message_id TEXT, acceptance_progress TEXT, alert_streak_since INTEGER, alert_count INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS daily_goal_checkpoints (
      id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, evidence TEXT NOT NULL,
      progress INTEGER NOT NULL DEFAULT 0, report TEXT, decision TEXT NOT NULL DEFAULT 'pending'
    , judgment TEXT)`,
  `CREATE TABLE IF NOT EXISTS daily_goal_timeline (
      id INTEGER PRIMARY KEY AUTOINCREMENT, goal_id TEXT NOT NULL, at INTEGER NOT NULL, text TEXT NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goal_cards (
      id TEXT PRIMARY KEY, kind TEXT NOT NULL, ref_id TEXT NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
      delivered_revision INTEGER NOT NULL DEFAULT 0, channel_id TEXT, message_id TEXT, intent INTEGER NOT NULL DEFAULT 0,
      delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS daily_goal_candidates (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, content TEXT NOT NULL, created_at INTEGER NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS developer_tool_test_jobs (
      owner TEXT NOT NULL, request_id TEXT NOT NULL, fingerprint TEXT NOT NULL,
      state TEXT NOT NULL, result TEXT, identity_json TEXT, PRIMARY KEY (owner, request_id)
    )`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_notifications (
      id TEXT PRIMARY KEY, channel TEXT NOT NULL, thread TEXT NOT NULL, text TEXT NOT NULL, state TEXT NOT NULL DEFAULT 'pending',
      retry_after INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_articles (
      id INTEGER PRIMARY KEY, url TEXT NOT NULL UNIQUE, state TEXT NOT NULL DEFAULT 'open',
      received_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
    )`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_receipts (
      team TEXT NOT NULL, channel TEXT NOT NULL, event_id TEXT NOT NULL, message_ts TEXT NOT NULL,
      thread_ts TEXT NOT NULL, article_id INTEGER NOT NULL REFERENCES knowledge_flow_articles(id),
      duplicate INTEGER NOT NULL, PRIMARY KEY(team, channel, event_id, article_id)
    )`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_memoria_publications (
        article_id INTEGER PRIMARY KEY, publication_key TEXT NOT NULL UNIQUE,
        remote_id INTEGER, next_attempt INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_publication_channel (
    singleton INTEGER PRIMARY KEY CHECK(singleton=1), guild TEXT NOT NULL, channel TEXT NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_thread_materials (
    notice TEXT NOT NULL, name TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(notice,name))`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_jobs (
    article_id INTEGER PRIMARY KEY, request_id TEXT NOT NULL UNIQUE, task_ref TEXT, repo TEXT, attempts INTEGER DEFAULT 0,
    body_hash TEXT, page TEXT, report TEXT, error TEXT, sync_status TEXT, retry_after INTEGER DEFAULT 0, generation INTEGER NOT NULL DEFAULT 0)`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_decisions (
      id INTEGER PRIMARY KEY, article_id INTEGER NOT NULL, action TEXT NOT NULL, document TEXT NOT NULL, actor TEXT NOT NULL,
      decided_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_documents (
      article_id INTEGER NOT NULL, kind TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(article_id,kind))`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_channels(
    platform TEXT NOT NULL, team TEXT NOT NULL, channel TEXT NOT NULL, PRIMARY KEY(platform,team,channel))`,
  `CREATE TABLE IF NOT EXISTS knowledge_flow_settings(name TEXT PRIMARY KEY, value TEXT NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS knowledge_search_requests (
    id INTEGER PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, channel TEXT NOT NULL, thread_ts TEXT,
    user_id TEXT, query TEXT NOT NULL, state TEXT NOT NULL, hits INTEGER NOT NULL DEFAULT 0,
    error TEXT, trial_context TEXT, received_at INTEGER NOT NULL, finished_at INTEGER)`,
  `CREATE TABLE IF NOT EXISTS knowledge_search_tags (
    doc_key TEXT PRIMARY KEY, body_hash TEXT NOT NULL, okf TEXT, attempts INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS discord_meeting_handoff (
      token_hash TEXT PRIMARY KEY, identity_json TEXT NOT NULL,
      guild_id TEXT NOT NULL, user_id TEXT NOT NULL, meeting_id TEXT NOT NULL,
      created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogues (
      id TEXT PRIMARY KEY, dialogue_key TEXT NOT NULL UNIQUE, projection TEXT NOT NULL,
      delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT,
      thread_id TEXT, guild_id TEXT, thread_intent INTEGER NOT NULL DEFAULT 0,
      card_id TEXT, card_intent INTEGER NOT NULL DEFAULT 0, delivered_revision INTEGER NOT NULL DEFAULT 0,
      next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogue_events (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, event TEXT NOT NULL, acknowledgement TEXT,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogue_surfaces (
      guild_id TEXT PRIMARY KEY, forum_id TEXT, intent INTEGER NOT NULL DEFAULT 0, next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogue_conversations (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, prompt TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'queued',
      output TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, started_at INTEGER,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogue_notices (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, projection TEXT NOT NULL,
      delivered INTEGER NOT NULL DEFAULT 0, intent INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS sprint_dialogue_choices (
      id TEXT PRIMARY KEY, dialogue_id TEXT NOT NULL, user_id TEXT NOT NULL, guild_id TEXT NOT NULL,
      thread_id TEXT NOT NULL, revision INTEGER NOT NULL, action TEXT NOT NULL, expires_at INTEGER NOT NULL,
      event_id TEXT
    )`,
  `CREATE TABLE IF NOT EXISTS actio_triage_days (
      date TEXT PRIMARY KEY, started INTEGER NOT NULL, report TEXT, delivery TEXT NOT NULL DEFAULT 'pending'
    )`,
  `CREATE TABLE IF NOT EXISTS actio_triage_proposals (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, plan TEXT NOT NULL, decision TEXT NOT NULL DEFAULT 'pending',
      actor TEXT, results TEXT NOT NULL DEFAULT '{}', question_id INTEGER UNIQUE,
      card_claimed INTEGER NOT NULL DEFAULT 0, result_claimed INTEGER NOT NULL DEFAULT 0
    )`,
  `CREATE TABLE IF NOT EXISTS actio_triage_writes (
      binding_key TEXT NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL,
      PRIMARY KEY (binding_key, task_id, revision)
    )`,
];

/** 後から足した列 (前の repo が足していたもの)。 [表, 列, 定義]。 */
const ADDED_COLUMNS: ReadonlyArray<readonly [string, string, string]> = [
  ["auto_loop_tasks", "category", "TEXT"],
  ["auto_loop_tasks", "stopSessionId", "TEXT"],
  ["daily_goals", "source_message_id", "TEXT"],
  ["daily_goals", "acceptance_progress", "TEXT"],
  ["daily_goals", "alert_streak_since", "INTEGER"],
  ["daily_goals", "alert_count", "INTEGER NOT NULL DEFAULT 0"],
  ["daily_goal_checkpoints", "judgment", "TEXT"],
  ["developer_tool_test_jobs", "identity_json", "TEXT"],
  ["knowledge_flow_jobs", "generation", "INTEGER NOT NULL DEFAULT 0"],
];

const INDEXES: readonly string[] = [
  `CREATE INDEX IF NOT EXISTS chore_runs_status ON chore_runs(status, created_at)`,
  `CREATE INDEX IF NOT EXISTS daily_goal_alerts_goal ON daily_goal_alerts(goal_id, at)`,
  `CREATE INDEX IF NOT EXISTS daily_goal_drafts_date ON daily_goal_drafts(business_date, status)`,
  `CREATE INDEX IF NOT EXISTS daily_goal_drafts_thread ON daily_goal_drafts(thread_id)`,
  `CREATE INDEX IF NOT EXISTS daily_goals_date ON daily_goals(date)`,
  `CREATE INDEX IF NOT EXISTS daily_goals_status ON daily_goals(status)`,
  `CREATE INDEX IF NOT EXISTS daily_goal_checkpoints_goal ON daily_goal_checkpoints(goal_id, at)`,
  `CREATE INDEX IF NOT EXISTS daily_goal_timeline_goal ON daily_goal_timeline(goal_id, id)`,
  `CREATE UNIQUE INDEX IF NOT EXISTS daily_goals_source_message ON daily_goals(source_message_id) WHERE source_message_id IS NOT NULL`,
  `CREATE INDEX IF NOT EXISTS knowledge_flow_hash ON knowledge_flow_jobs(body_hash)`,
  `CREATE INDEX IF NOT EXISTS discord_meeting_handoff_expiry ON discord_meeting_handoff(expires_at)`,
  `CREATE INDEX IF NOT EXISTS discord_meeting_handoff_member ON discord_meeting_handoff(guild_id,user_id,created_at)`,
];

function columnsOf(db: Database.Database, table: string): Set<string> {
  return new Set((db.prepare(`PRAGMA table_info("${table}")`).all() as Array<{ name: string }>).map((column) => column.name));
}

export const firstUseTablesMigration: NumberedMigration = {
  version: 181,
  name: "first-use-tables",
  source: "move first-use tables (41 tables: auto_loop_* / chore_runs / daily_goal_* / developer_tool_test_jobs / knowledge_flow_* / knowledge_search_* / discord_meeting_handoff / sprint_dialogue* / actio_triage_*) and their indexes into the ledger v1",
  up(db) {
    for (const statement of TABLES) db.exec(statement);
    for (const [table, column, definition] of ADDED_COLUMNS) {
      if (!columnsOf(db, table).has(column)) db.exec(`ALTER TABLE ${table} ADD COLUMN ${column} ${definition}`);
    }
    for (const statement of INDEXES) db.exec(statement);
  },
};
