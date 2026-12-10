/**
 * Colab の実行の台帳 (`cloud-work/colab/colab-runs.sqlite`) の migration と開き方 (spec/feature/cloud-work-colab.md)。
 *
 * 表は台帳と指紋のある migration で作る (src/db/side-store/side-db.ts)。 当てた migration は凍結する。
 *   1: 元の表と索引 (開いたときに作っていた形。 既にあるファイルはそのまま台帳に載る)
 *   2: 解放した時刻 (`released_at`)。 保存期間 (解放から 180 日で行を消す) の起点
 *
 * SRP: migration と開き方だけ。 読み書きは colab-journal.ts、 期限の消去は colab-journal-retention.ts。
 */

import { join } from "node:path";

import { openSideDb } from "../db/side-store/side-db.js";
import { sqlMigration } from "../db/side-store/sql-migration.js";
import type { DbPort } from "../db/port/types.js";

export const COLAB_JOURNAL_FILE = "colab-runs.sqlite";

export const COLAB_JOURNAL_MIGRATIONS = Object.freeze([
  sqlMigration({
    version: 1,
    name: "colab-journal-baseline",
    statements: [
      `CREATE TABLE IF NOT EXISTS runs (
        id TEXT PRIMARY KEY, fingerprint TEXT NOT NULL UNIQUE, owner_scope TEXT NOT NULL, payload TEXT NOT NULL,
        active INTEGER NOT NULL, lease_owner TEXT NOT NULL, lease_until INTEGER NOT NULL,
        created_at INTEGER NOT NULL
      )`,
      `CREATE UNIQUE INDEX IF NOT EXISTS single_active_colab_run ON runs(active) WHERE active = 1`,
      `CREATE INDEX IF NOT EXISTS colab_run_scope ON runs(owner_scope, created_at DESC)`,
    ],
  }),
  sqlMigration({
    version: 2,
    name: "colab-journal-released-at",
    statements: [
      `ALTER TABLE runs ADD COLUMN released_at INTEGER`,
      // 既に解放した行は、 解放の時刻を持たないので作った時刻で埋める (実行は deadline までで終わる)。
      `UPDATE runs SET released_at = created_at WHERE active = 0`,
      `CREATE INDEX IF NOT EXISTS colab_runs_released ON runs(released_at) WHERE active = 0`,
    ],
  }),
]);

export function colabJournalPath(root: string): string {
  return join(root, COLAB_JOURNAL_FILE);
}

export async function openColabJournalDb(root: string, options: { onlyIfExists: true }): Promise<DbPort | null>;
export async function openColabJournalDb(root: string, options?: { onlyIfExists?: false }): Promise<DbPort>;
export async function openColabJournalDb(root: string, options: { onlyIfExists?: boolean } = {}): Promise<DbPort | null> {
  return openSideDb("cloud_colab", COLAB_JOURNAL_MIGRATIONS, {
    path: colabJournalPath(root), onlyIfExists: options.onlyIfExists, directoryMode: 0o700,
  });
}
