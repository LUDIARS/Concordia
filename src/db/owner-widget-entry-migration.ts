import type { NumberedMigration } from "./migrator.js";

/**
 * 本人のウィジェットからの入口用テーブル (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * - owner_device_keys: 端末の鍵の SHA-256 ハッシュのみを保存する (平文は保存しない。CC-UL-INV-11/13)。
 * - owner_entry_receipts: 同じ (endpoint, request_id) の POST 再送でタスク作成・起動・セッション入力を
 *   増やさず最初の結果を返すためのべき等記録 (CC-UL-INV-12)。秘密値は保存しない。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS owner_device_keys (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    key_hash TEXT NOT NULL UNIQUE,
    issued_at INTEGER NOT NULL,
    revoked_at INTEGER,
    last_used_at INTEGER
  )`,
  `CREATE INDEX IF NOT EXISTS idx_owner_device_keys_active ON owner_device_keys (revoked_at, issued_at DESC)`,
  `CREATE TABLE IF NOT EXISTS owner_entry_receipts (
    endpoint TEXT NOT NULL,
    request_id TEXT NOT NULL,
    status_code INTEGER NOT NULL,
    response_json TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    PRIMARY KEY (endpoint, request_id)
  )`,
  `CREATE INDEX IF NOT EXISTS idx_owner_entry_receipts_created ON owner_entry_receipts (created_at DESC)`,
];

export const ownerWidgetEntryMigration: NumberedMigration = {
  version: 189,
  name: "owner-widget-entry",
  source: "Owner widget entry tables (owner_device_keys, owner_entry_receipts) and indexes",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
