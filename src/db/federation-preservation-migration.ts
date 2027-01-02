import type { NumberedMigration } from "./migrator.js";

/**
 * 連合の情報保全 (migration 192、運営エンジン項目 2)。
 *
 * 本社 Cc が単一障害点でも、ランナー側・各拠点環境側で情報を失わないための台帳を 3 つ足す。
 *
 * - `federation_site_inbox` (拠点): 本社から届いた event を ack する前に永続化する。
 *   処理に失敗しても行が残り、再起動・再接続で再処理する。seq が主キーなので
 *   本社の再送は重複処理にならない (処理済みなら ack だけ返す)。
 * - `federation_site_outbox` (拠点): 本社への egress / mirror-open 依頼を送る前に
 *   永続化する。リンク断・結果待ち時間切れでも行が残り、再接続後に同じ
 *   request_id で再送する。
 * - `federation_hq_receipts` (本社): 拠点からの依頼の受領台帳。同じ
 *   (site_id, kind, request_id) は 1 回だけ実行し、再送には保存した結果を返す。
 *   実行中に本社が落ちた行は `executing` のまま残り、再送では再実行せず
 *   結果不明として返す (Discord 二重投稿を避け、照合は台帳で行う)。
 *
 * 価値 UX-CC-W5 / UX-CC-S3、不変条件 CC-INV-03 (重複防止と結果照合)。
 */
export const federationPreservationMigration: NumberedMigration = {
  version: 192,
  name: "federation-preservation",
  source: "Add federation_site_inbox, federation_site_outbox and federation_hq_receipts for site-side information preservation",
  up(db) {
    db.exec(`CREATE TABLE IF NOT EXISTS federation_site_inbox (
      seq INTEGER PRIMARY KEY,
      payload TEXT NOT NULL,
      received_at INTEGER NOT NULL,
      processed_at INTEGER,
      attempts INTEGER NOT NULL DEFAULT 0,
      last_error TEXT
    )`);
    db.exec(`CREATE INDEX IF NOT EXISTS idx_federation_site_inbox_unprocessed
      ON federation_site_inbox(processed_at, seq)`);
    db.exec(`CREATE TABLE IF NOT EXISTS federation_site_outbox (
      request_id TEXT PRIMARY KEY,
      kind TEXT NOT NULL CHECK (kind IN ('egress', 'mirror-open')),
      frame TEXT NOT NULL,
      state TEXT NOT NULL DEFAULT 'pending' CHECK (state IN ('pending', 'unknown')),
      attempts INTEGER NOT NULL DEFAULT 0,
      last_error TEXT,
      created_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL
    )`);
    db.exec(`CREATE INDEX IF NOT EXISTS idx_federation_site_outbox_created
      ON federation_site_outbox(created_at)`);
    db.exec(`CREATE TABLE IF NOT EXISTS federation_hq_receipts (
      site_id TEXT NOT NULL,
      kind TEXT NOT NULL CHECK (kind IN ('egress', 'mirror-open')),
      request_id TEXT NOT NULL,
      payload_hash TEXT NOT NULL,
      state TEXT NOT NULL DEFAULT 'executing' CHECK (state IN ('executing', 'completed')),
      result TEXT,
      created_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL,
      PRIMARY KEY (site_id, kind, request_id)
    )`);
    db.exec(`CREATE INDEX IF NOT EXISTS idx_federation_hq_receipts_updated
      ON federation_hq_receipts(updated_at)`);
  },
};
