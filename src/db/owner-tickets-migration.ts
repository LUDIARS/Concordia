import type { NumberedMigration } from "./migrator.js";

/**
 * 本人の券 (owner_tickets) の永続テーブル (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * 本人の指示 1 件につき 1 枚、Concordia の中だけで作って使う使い捨ての記録。
 * 外へ渡す値 (トークン・ハッシュ・期限・失効) は持たない。
 * 同一 (proposal_id, request_id) の再送・同時実行でも 1 枚だけになるよう UNIQUE 制約を置く。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS owner_tickets (
    id TEXT PRIMARY KEY,
    issued_at INTEGER NOT NULL,
    issued_via TEXT NOT NULL,
    evidence TEXT NOT NULL,
    issued_by TEXT NOT NULL,
    proposal_id TEXT NOT NULL,
    request_id TEXT NOT NULL,
    project TEXT,
    consumed_at INTEGER NOT NULL,
    launched_session_id TEXT,
    UNIQUE (proposal_id, request_id)
  )`,
  `CREATE INDEX IF NOT EXISTS idx_owner_tickets_issued_at ON owner_tickets (issued_at DESC)`,
  `CREATE INDEX IF NOT EXISTS idx_owner_tickets_proposal ON owner_tickets (proposal_id)`,
];

export const ownerTicketsMigration: NumberedMigration = {
  version: 187,
  name: "owner-tickets",
  source: "Owner tickets durable table (owner_tickets) and audit/proposal indexes",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
