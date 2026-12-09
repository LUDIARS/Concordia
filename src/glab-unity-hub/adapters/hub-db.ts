/**
 * GLab-UnityHub が所有する保管庫 (`glab-unity-hub.sqlite`) の migration と開き方。
 *
 * Concordia 本体の DB とは別ファイルにする (モジュールを外しても本体のスキーマが変わらないように)。 Hub worker と
 * 本体 (Discord の `/glab-unity-token`・GitHub の webhook) が同じファイルを WAL で共有する。 Postgres では同じ DB の
 * 別スキーマへ移す (src/db/side-store/side-stores.ts)。 スキーマの作成と削除はモジュールの手順に持たせる。
 *
 * 表は台帳と指紋のある migration で作る (src/db/side-store/side-db.ts)。 当てた migration は凍結する。
 *   1: 元の 5 表 (開いたときに作り、 版を `PRAGMA user_version = 1` で持っていた形。 既にあるファイルはそのまま
 *      台帳に載る。 user_version が 1 より大きいファイルは知らない形なので止める)
 *   2: 保存期間の掃除のための索引
 *
 * 時刻は ISO 8601 の文字列 (`Date#toISOString` の 24 文字、 UTC) で持ち、 文字列の大小で比べる。 書くときは
 * `canonicalIso` で形を確かめる (形が揃っていないと大小の比較が崩れる)。 Postgres へ移すときに timestamptz に
 * 直すなら、 比べる式も直す (移行の C-7)。
 *
 * @implements spec/feature/glab-unity-hub.md §1 / §2 (GUH-STORE)
 */

import { queryOne } from "../../db/port/db-port.js";
import { openSideDb } from "../../db/side-store/side-db.js";
import { sqlMigration } from "../../db/side-store/sql-migration.js";
import type { DbPort } from "../../db/port/types.js";

/** 台帳より前に使っていた版 (`PRAGMA user_version`)。 */
export const GLAB_UNITY_HUB_LEGACY_USER_VERSION = 1;

export const GLAB_UNITY_HUB_MIGRATIONS = Object.freeze([
  sqlMigration({
    version: 1,
    name: "glab-unity-hub-baseline",
    async precheck(tx) {
      const row = await queryOne<{ user_version: number }>(tx, "PRAGMA user_version");
      const version = Number(row?.user_version ?? 0);
      if (version > GLAB_UNITY_HUB_LEGACY_USER_VERSION) throw new Error(`glab_unity_hub_schema_unknown (user_version ${version})`);
    },
    statements: [
      `CREATE TABLE IF NOT EXISTS glab_unity_tokens (
        id TEXT PRIMARY KEY,
        token_hash TEXT NOT NULL UNIQUE,
        display_prefix TEXT NOT NULL,
        discord_user_id TEXT NOT NULL,
        guild_id TEXT NOT NULL,
        label TEXT,
        created_at TEXT NOT NULL,
        expires_at TEXT NOT NULL,
        last_used_at TEXT,
        revoked_at TEXT
      )`,
      `CREATE INDEX IF NOT EXISTS glab_unity_tokens_user ON glab_unity_tokens(discord_user_id)`,
      `CREATE INDEX IF NOT EXISTS glab_unity_tokens_revoked ON glab_unity_tokens(revoked_at)`,
      `CREATE TABLE IF NOT EXISTS glab_unity_audit (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        at TEXT NOT NULL,
        kind TEXT NOT NULL,
        token_id TEXT,
        discord_user_id TEXT,
        country TEXT,
        ip TEXT,
        operation TEXT NOT NULL,
        result TEXT NOT NULL,
        detail TEXT
      )`,
      `CREATE INDEX IF NOT EXISTS glab_unity_audit_at ON glab_unity_audit(at)`,
      `CREATE TABLE IF NOT EXISTS glab_unity_calliope (
        project TEXT PRIMARY KEY,
        payload TEXT NOT NULL,
        generated_at TEXT NOT NULL
      )`,
      `CREATE TABLE IF NOT EXISTS glab_unity_spec_jobs (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        repo TEXT NOT NULL,
        pr_number INTEGER NOT NULL,
        head_sha TEXT NOT NULL,
        pr_url TEXT NOT NULL,
        title TEXT NOT NULL,
        draft INTEGER NOT NULL DEFAULT 0,
        enqueued_at TEXT NOT NULL,
        claimed_at TEXT,
        done_at TEXT,
        error TEXT,
        UNIQUE(repo, pr_number, head_sha)
      )`,
      `CREATE TABLE IF NOT EXISTS glab_unity_spec_drafts (
        id TEXT PRIMARY KEY,
        project TEXT NOT NULL,
        repo TEXT NOT NULL,
        pr_number INTEGER NOT NULL,
        pr_url TEXT NOT NULL,
        head_sha TEXT NOT NULL,
        title TEXT NOT NULL,
        praeforma_project_id TEXT NOT NULL,
        fragment_id TEXT,
        reconstruction_id TEXT,
        status TEXT NOT NULL,
        body TEXT NOT NULL,
        reviewed_by TEXT,
        review_comment TEXT,
        created_at TEXT NOT NULL,
        updated_at TEXT NOT NULL,
        UNIQUE(repo, pr_number, head_sha)
      )`,
      `CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_project ON glab_unity_spec_drafts(project, updated_at)`,
    ],
  }),
  sqlMigration({
    version: 2,
    name: "glab-unity-hub-retention-indexes",
    statements: [
      `CREATE INDEX IF NOT EXISTS glab_unity_tokens_expires ON glab_unity_tokens(expires_at)`,
      `CREATE INDEX IF NOT EXISTS glab_unity_spec_jobs_done ON glab_unity_spec_jobs(done_at)`,
      `CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_updated ON glab_unity_spec_drafts(updated_at)`,
      `CREATE INDEX IF NOT EXISTS glab_unity_spec_drafts_reviewer ON glab_unity_spec_drafts(reviewed_by)`,
      `CREATE INDEX IF NOT EXISTS glab_unity_audit_user ON glab_unity_audit(discord_user_id)`,
    ],
  }),
]);

/** ISO 8601 の正規の形 (`Date#toISOString`) か確かめて返す。 違えば投げる (文字列の大小の比較を崩さない)。 */
export function canonicalIso(value: string): string {
  const parsed = Date.parse(value);
  if (!Number.isFinite(parsed) || new Date(parsed).toISOString() !== value) throw new Error(`glab_unity_hub_time_not_canonical: ${value}`);
  return value;
}

export function canonicalIsoOrNull(value: string | null): string | null {
  return value === null ? null : canonicalIso(value);
}

/** ファイルを開いて migration を当てる。 `:memory:` はテスト用。 `onlyIfExists` でファイルが無ければ null。 */
export async function openGlabUnityHubDb(path: string, options: { onlyIfExists: true }): Promise<DbPort | null>;
export async function openGlabUnityHubDb(path: string, options?: { onlyIfExists?: false }): Promise<DbPort>;
export async function openGlabUnityHubDb(path: string, options: { onlyIfExists?: boolean } = {}): Promise<DbPort | null> {
  return openSideDb("glab_unity_hub", GLAB_UNITY_HUB_MIGRATIONS, { path, onlyIfExists: options.onlyIfExists });
}
