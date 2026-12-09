/**
 * AWS の実行の台帳 (`cloud-work/aws/runs.sqlite`) の migration と開き方 (spec/feature/cloud-work-aws.md)。
 *
 * 表は台帳と指紋のある migration で作る (src/db/side-store/side-db.ts)。 当てた migration は凍結する。
 *   1: 元の 2 表と索引 (開いたときに作っていた形。 既にあるファイルはそのまま台帳に載る)
 *   2: 解放を確かめた時刻 (`released_at`)。 保存期間 (解放から 30 日で引数を空に、 180 日で行を消す) の起点
 *
 * SRP: migration と開き方だけ。 読み書きは aws-journal.ts、 期限の消去は aws-journal-retention.ts。
 */

import { openSideDb } from "../db/side-store/side-db.js";
import { sqlMigration } from "../db/side-store/sql-migration.js";
import type { DbPort } from "../db/port/types.js";

export const AWS_JOURNAL_MIGRATIONS = Object.freeze([
  sqlMigration({
    version: 1,
    name: "aws-journal-baseline",
    statements: [
      `CREATE TABLE IF NOT EXISTS aws_runs (
        id TEXT PRIMARY KEY, scope TEXT NOT NULL, target TEXT NOT NULL, fingerprint TEXT NOT NULL UNIQUE,
        created_at INTEGER NOT NULL, active INTEGER NOT NULL, version INTEGER NOT NULL DEFAULT 0, payload TEXT NOT NULL
      )`,
      `CREATE UNIQUE INDEX IF NOT EXISTS aws_one_active_target ON aws_runs(target) WHERE active = 1`,
      `CREATE INDEX IF NOT EXISTS aws_runs_scope ON aws_runs(scope, created_at DESC)`,
      `CREATE TABLE IF NOT EXISTS aws_proposals (
        id TEXT PRIMARY KEY, session TEXT NOT NULL, scope TEXT NOT NULL, expires_at INTEGER NOT NULL, payload TEXT NOT NULL
      )`,
    ],
  }),
  sqlMigration({
    version: 2,
    name: "aws-journal-released-at",
    statements: [
      `ALTER TABLE aws_runs ADD COLUMN released_at INTEGER`,
      // 既に解放済み (active = 0) の行は、 解放の時刻を持たないので作った時刻で埋める (実行は deadline までで終わる)。
      `UPDATE aws_runs SET released_at = created_at WHERE active = 0`,
      `CREATE INDEX IF NOT EXISTS aws_runs_released ON aws_runs(released_at) WHERE active = 0`,
      `CREATE INDEX IF NOT EXISTS aws_proposals_expires ON aws_proposals(expires_at)`,
    ],
  }),
]);

export async function openAwsJournalDb(path: string, options: { onlyIfExists: true }): Promise<DbPort | null>;
export async function openAwsJournalDb(path: string, options?: { onlyIfExists?: false }): Promise<DbPort>;
export async function openAwsJournalDb(path: string, options: { onlyIfExists?: boolean } = {}): Promise<DbPort | null> {
  return openSideDb("cloud_aws", AWS_JOURNAL_MIGRATIONS, { path, onlyIfExists: options.onlyIfExists, directoryMode: 0o700 });
}
