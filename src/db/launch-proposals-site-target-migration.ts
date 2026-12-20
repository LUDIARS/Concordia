import type { NumberedMigration } from "./migrator.js";

/**
 * 起動の提案 (launch_proposals) を自己管理の拠点実行先 (段 8) へ拡張する migration 190。
 *
 * - state CHECK 制約へ `site_pending` (拠点で承認待ち) を追加する。
 * - `target_site_id` (本社: 転送先の拠点 ID)、`site_proposal_id` (本社: 拠点側の提案 ID)、
 *   `hq_proposal_id` (拠点: 本社側の提案 ID) の 3 列と検索インデックスを追加する。
 * - 既存の launch_proposals 行はそのまま保持する。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 実行先: 自己管理の拠点 (CC-UL-INV-19/20)
 */
const CREATE_REBUILT_TABLE = `CREATE TABLE launch_proposals_v190 (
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
  state TEXT NOT NULL CHECK (state IN ('pending', 'site_pending', 'approved', 'launched', 'launch_failed', 'dismissed', 'expired')),
  selected_stages_json TEXT,
  selected_commander TEXT,
  selected_target TEXT,
  run_note TEXT,
  ticket_id TEXT,
  launched_session_id TEXT,
  launch_error TEXT,
  dismiss_reason TEXT,
  target_site_id TEXT,
  site_proposal_id TEXT,
  hq_proposal_id TEXT,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL
)`;

const COPY_ROWS = `INSERT INTO launch_proposals_v190 (
  id, kind, source_key, project, title, body,
  task_reference, preferred_target, origin_ref, issuer,
  state, selected_stages_json, selected_commander, selected_target,
  run_note, ticket_id, launched_session_id, launch_error, dismiss_reason,
  target_site_id, site_proposal_id, hq_proposal_id,
  created_at, updated_at, expires_at
)
SELECT
  id, kind, source_key, project, title, body,
  task_reference, preferred_target, origin_ref, issuer,
  state, selected_stages_json, selected_commander, selected_target,
  run_note, ticket_id, launched_session_id, launch_error, dismiss_reason,
  NULL, NULL, NULL,
  created_at, updated_at, expires_at
FROM launch_proposals`;

const INDEX_STATEMENTS: readonly string[] = [
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_state_created ON launch_proposals (state, created_at DESC)`,
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_pending_expires ON launch_proposals (state, expires_at)`,
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_target_site ON launch_proposals (target_site_id, state)`,
  `CREATE INDEX IF NOT EXISTS idx_launch_proposals_hq_proposal ON launch_proposals (hq_proposal_id)`,
];

export const launchProposalsSiteTargetMigration: NumberedMigration = {
  version: 190,
  name: "launch-proposals-site-target",
  source: "Extend launch_proposals with site_pending state and federation site proposal columns (target_site_id, site_proposal_id, hq_proposal_id)",
  up(db) {
    const columns = (db.prepare("PRAGMA table_info(launch_proposals)").all() as Array<{ name: string }>)
      .map((row) => row.name);
    const tableSql = (db.prepare("SELECT sql FROM sqlite_master WHERE type='table' AND name='launch_proposals'").get() as
      | { sql?: string }
      | undefined)?.sql ?? "";
    const alreadyMigrated = columns.includes("target_site_id")
      && columns.includes("site_proposal_id")
      && columns.includes("hq_proposal_id")
      && tableSql.includes("'site_pending'");

    if (!alreadyMigrated) {
      db.exec(CREATE_REBUILT_TABLE);
      db.exec(COPY_ROWS);
      db.exec("DROP TABLE launch_proposals");
      db.exec("ALTER TABLE launch_proposals_v190 RENAME TO launch_proposals");
    }
    for (const statement of INDEX_STATEMENTS) {
      db.exec(statement);
    }
  },
};
