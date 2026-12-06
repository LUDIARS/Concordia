import Database from "better-sqlite3";
import { dirname } from "node:path";
import { mkdirSync } from "node:fs";
import { applyMigrations } from "./schema.js";
import { purgeRetiredPersonalUsage } from "./retired-personal-usage-purge.js";
import { createChildLogger } from "../shared/logger.js";

const log = createChildLogger("db");

let db: Database.Database | null = null;

/** WAL ファイルを checkpoint 後に切り詰める上限 (64MB)。 wal-guard.ts の警告閾値と揃える。 */
export const WAL_JOURNAL_SIZE_LIMIT_BYTES = 64 * 1024 * 1024;

export function openDb(path: string): Database.Database {
  if (db) return db;
  mkdirSync(dirname(path), { recursive: true });
  db = new Database(path);
  applySecureDelete(db);
  applyMigrations(db);
  // WAL ファイルの上限。 既定 (-1 = 無制限) だと、 長時間リーダーに checkpoint を阻まれた
  // 間に膨らんだ WAL (2026-09-01 実測 375MB = DB 本体と同サイズ) が checkpoint 完了後も
  // 縮まず、 以降の毎コミットの自動 checkpoint 試行が数百 ms〜1 秒イベントループを止める。
  // checkpoint 完了時に 64MB まで切り詰める (spec/plan/2026-09-01-cc-event-loop-diet.md)。
  db.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
  // 撤去した経路が残した個人契約の利用枠を消す (2026-12-06 C1・C2)。 件数だけ残し、 値は出さない。
  const purged = purgeRetiredPersonalUsage(db);
  if (purged.walCheckpointed !== null) {
    log.info(
      { siteUsageRows: purged.siteUsageRows, limitSampleRows: purged.limitSampleRows, walCheckpointed: purged.walCheckpointed },
      "retired personal usage purged",
    );
  }
  return db;
}

/**
 * 消した行の中身をファイル上でゼロ埋めする (spec/data/log-retention.md §6.2)。 既定のままだと
 * DELETE / UPDATE 後も旧い値が空きページに残り、 ファイルを直接読めば取り出せる。 接続ごとの
 * 設定なので、 この DB を開く全経路 (openDb) で有効にする。 migration の削除にも効くよう、
 * migration より前に設定する。
 */
export function applySecureDelete(target: Database.Database): void {
  target.pragma("secure_delete = ON");
}

export function currentDb(): Database.Database {
  if (!db) throw new Error("Concordia DB is not open. Call openDb() first.");
  return db;
}

export function closeDb(): void {
  if (db) {
    db.close();
    db = null;
  }
}
