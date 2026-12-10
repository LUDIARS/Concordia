/**
 * クラウド作業の観測の保管庫 (`observations.sqlite`) を開く (spec/feature/cloud-observation.md)。
 *
 * 置き場は env `CONCORDIA_ARTIFACT_ROOT` のディレクトリの直下 (Concordia の作業ディレクトリの外)。 受信プロセス
 * (`concordia-cloud-artifact`) と本体 (Discord の配達・回答、 Cloud Work の status、 掃除、 人単位の削除) が開く。
 * シンボリックリンクのディレクトリ・ファイルは拒む。
 *
 * 表は台帳と指紋のある migration で作る (src/db/side-store/side-db.ts)。 当てた migration は凍結する。
 *   1: 元の 3 表 (開いたときに作っていた形。 既にあるファイルはそのまま台帳に載る)
 *   2: 保存期間のための時刻 (最後の受信か回答の時刻・本文を空にした時刻・画像の受信と配達の時刻)
 *
 * SRP: 置き場の検査と migration と開き方だけ。 読み書きは store.ts、 期限の消去は retention-repo.ts。
 */

import { lstatSync } from "node:fs";
import { join } from "node:path";

import { openSideDb } from "../db/side-store/side-db.js";
import { sqlMigration } from "../db/side-store/sql-migration.js";
import type { DbPort } from "../db/port/types.js";

export const OBSERVATION_DB_FILE = "observations.sqlite";

export const OBSERVATION_MIGRATIONS = Object.freeze([
  sqlMigration({
    version: 1,
    name: "observation-baseline",
    statements: [
      `CREATE TABLE IF NOT EXISTS observation_runs (
        target TEXT NOT NULL, attempt TEXT NOT NULL, state TEXT NOT NULL, revision INTEGER NOT NULL,
        PRIMARY KEY(target, attempt))`,
      `CREATE TABLE IF NOT EXISTS observation_events (
        target TEXT NOT NULL, attempt TEXT NOT NULL, sequence INTEGER NOT NULL, event TEXT NOT NULL,
        PRIMARY KEY(target, attempt, sequence))`,
      `CREATE TABLE IF NOT EXISTS observation_previews (
        target TEXT NOT NULL, attempt TEXT NOT NULL, id TEXT NOT NULL, sha TEXT NOT NULL,
        name TEXT NOT NULL, bytes BLOB NOT NULL, PRIMARY KEY(target, attempt, id))`,
    ],
  }),
  sqlMigration({
    version: 2,
    name: "observation-retention-clock",
    statements: [
      // 最後の受信か回答の時刻 (ms)。 本文の 30 日と行の 180 日はここから数える。
      `ALTER TABLE observation_runs ADD COLUMN updated_at INTEGER NOT NULL DEFAULT 0`,
      // 本文 (要約・質問・回答・イベントの文・画像) を空にした時刻。 空にした run は受信も回答も受けない。
      `ALTER TABLE observation_runs ADD COLUMN body_cleared_at INTEGER`,
      `ALTER TABLE observation_previews ADD COLUMN received_at INTEGER NOT NULL DEFAULT 0`,
      // Discord のフォーラムへ配達した時刻。 画像はここから 7 日で消す。
      `ALTER TABLE observation_previews ADD COLUMN delivered_at INTEGER`,
      // 既にある行は state の時刻から埋める (最後の受信と回答の遅い方)。
      `UPDATE observation_runs SET updated_at = MAX(
         COALESCE(json_extract(state, '$.lastReceivedAt'), 0),
         COALESCE(json_extract(state, '$.question.answer.receivedAt'), 0))`,
      `UPDATE observation_previews SET received_at = COALESCE((SELECT r.updated_at FROM observation_runs r
         WHERE r.target = observation_previews.target AND r.attempt = observation_previews.attempt), 0)`,
      `CREATE INDEX IF NOT EXISTS observation_runs_updated ON observation_runs(updated_at)`,
      `CREATE INDEX IF NOT EXISTS observation_previews_delivered ON observation_previews(delivered_at)`,
    ],
  }),
]);

/** 置き場を確かめる。 ディレクトリでない・シンボリックリンクなら投げる (開く前に同期で確かめる)。 */
export function validateObservationRoot(root: string): string {
  const info = lstatSync(root);
  if (!info.isDirectory() || info.isSymbolicLink()) throw new Error("observation_root_invalid");
  const path = join(root, OBSERVATION_DB_FILE);
  try {
    if (lstatSync(path).isSymbolicLink()) throw new Error("observation_file_invalid");
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== "ENOENT") throw error;
  }
  return path;
}

export interface OpenObservationDbOptions {
  /** 読み取り専用 (Cloud Work の status)。 ファイルが無ければ投げる。 */
  readonly readOnly?: boolean;
  /** ファイルが無ければ作らずに null (掃除と人単位の削除)。 */
  readonly onlyIfExists?: boolean;
}

export async function openObservationDb(root: string, options: OpenObservationDbOptions & { onlyIfExists: true }): Promise<DbPort | null>;
export async function openObservationDb(root: string, options?: OpenObservationDbOptions): Promise<DbPort>;
export async function openObservationDb(root: string, options: OpenObservationDbOptions = {}): Promise<DbPort | null> {
  const path = validateObservationRoot(root);
  return openSideDb("cloud_observation", OBSERVATION_MIGRATIONS, {
    path,
    readOnly: options.readOnly,
    onlyIfExists: options.onlyIfExists,
    // 受信は 1 件ずつ短く書くので、 ロックは短く待って断る (受信側は 409 で送り直させる)。
    busyTimeoutMs: options.readOnly ? 250 : 1_000,
  });
}
