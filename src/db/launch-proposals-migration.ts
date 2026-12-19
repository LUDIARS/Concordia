import type { NumberedMigration } from "./migrator.js";

/**
 * 起動の提案 (launch_proposals) の永続テーブル (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * 持ち主が登録したタスク (`owner-task`)・カイゼンの修正案 (`kaizen-fix`)・出し手の依頼 (`agent-request`) の
 * 本体と状態 (`pending` → `approved` → `launched` / `launch_failed`、または `dismissed` / `expired`) を保持する。
 * `source_key` 一意制約で同一出所の重複作成を防ぐ。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS launch_proposals (
    id TEXT PRIMARY KEY,
    kind TEXT NOT NULL CHECK (kind IN ('owner-task', 'kaizen-fix', 'agent-request')),
    source_key TEXT NOT NULL UNIQUE,
    project TEXT,
    title TEXT NOT NULL,
    body TEXT NOT NULL,
    task_reference TEXT,
    preferred_target TEXT,
    origin_ref TEXT,
    issuer TEXT,
    state TEXT NOT NULL CHECK (state IN ('pending', 'approved', 'launched', 'launch_failed', 'dismissed', 'expired')),
    selected_stages_json TEXT,
    selected_commander TEXT,
    selected_target TEXT,
    run_note TEXT,
    ticket_id TEXT,
    launched_session_id TEXT,
    launch_error TEXT,
    dismiss_reason TEXT,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL
  )`,
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_state_created ON launch_proposals (state, created_at DESC)`,
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_pending_expires ON launch_proposals (state, expires_at)`,
];

export const launchProposalsMigration: NumberedMigration = {
  version: 188,
  name: "launch-proposals",
  source: "Launch proposals durable table (launch_proposals) and state/expiry indexes",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
