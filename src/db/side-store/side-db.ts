/**
 * 本体の DB とは別の SQLite ファイル (別の保管庫) を、 本体と同じ非同期の口 (spec/design/db-port.md) で開く。
 *
 * 対象は 4 つ (side-stores.ts の一覧): クラウド作業の観測・AWS の実行の台帳・Colab の実行の台帳・GLab-UnityHub。
 * どれも本体の DB と同じトランザクションで書く必要は無く、 Postgres では同じ DB の別スキーマへ移す
 * (移行の設計 D13)。 その時に口の中身だけを差し替えられるよう、 ここでは次のことを揃える。
 *
 *   - 表は開いたときの `CREATE TABLE IF NOT EXISTS` ではなく、 台帳と指紋のある migration (`migrateOnPort`) で作る。
 *     台帳 (`schema_migrations`・`schema_meta`) は保管庫ごとに持つ (Postgres ではスキーマごとに持つ)。
 *   - 消した行の中身をファイル上でゼロ埋めする (`secure_delete`、 本体と同じ。 spec/data/log-retention.md §6.2)。
 *   - WAL で開き、 checkpoint の後に WAL を切り詰める上限を付ける (本体と同じ値)。
 *
 * 読み取り専用で開くときは migration を当てない (書き込める側が当てる)。
 *
 * env で Postgres を選んでいれば (src/db/db-target.ts)、 同じ Postgres の保管庫ごとのスキーマ (`postgresSchema`) を開き、
 * Postgres の台帳 (src/db/postgres/side-store-migrations.ts) を当てる。 渡された SQLite の migration は使わない。
 * `onlyIfExists` はスキーマが無ければ null。 Postgres の版は動的な import で読む (SQLite では読み込まない)。
 *
 * SRP: 別の保管庫のファイルの開き方だけ。 どの表をどう読み書きするかは各保管庫の repo。
 */

import Database from "better-sqlite3";
import { mkdir } from "node:fs/promises";
import { dirname } from "node:path";

import { WAL_JOURNAL_SIZE_LIMIT_BYTES } from "../index.js";
import { migrateOnPort, type PortMigration } from "../port-migrator.js";
import { createSqliteDbPort } from "../port/sqlite-driver.js";
import type { DbPort } from "../port/types.js";
import { resolveDbTarget, type PostgresTarget } from "../db-target.js";
import { sideStoreDefinition, type SideStoreName } from "./side-stores.js";
import { pathExists } from "./path-exists.js";

export interface OpenSideDbOptions {
  /** ファイルのパス。 `:memory:` はテスト用。 */
  readonly path: string;
  /** 読み取り専用で開く (migration を当てない)。 ファイルが無ければ投げる。 */
  readonly readOnly?: boolean;
  /** ファイルが無ければ作らずに null を返す (掃除と人単位の削除が、 使っていない保管庫を作らないように)。 */
  readonly onlyIfExists?: boolean;
  /** ディレクトリを作るときの mode。 */
  readonly directoryMode?: number;
  /** ロックを待つ時間 (ms)。 */
  readonly busyTimeoutMs?: number;
  /** migration の時刻 (テスト用)。 */
  readonly nowMs?: () => number;
}

const DEFAULT_BUSY_TIMEOUT_MS = 5_000;

/** 保管庫の名前と migration を受けて、 ファイルを口で開く。 `onlyIfExists` でファイルが無ければ null。 */
export async function openSideDb(
  name: SideStoreName,
  migrations: readonly PortMigration[],
  options: OpenSideDbOptions & { onlyIfExists: true },
): Promise<DbPort | null>;
export async function openSideDb(
  name: SideStoreName,
  migrations: readonly PortMigration[],
  options: OpenSideDbOptions,
): Promise<DbPort>;
export async function openSideDb(
  name: SideStoreName,
  migrations: readonly PortMigration[],
  options: OpenSideDbOptions,
): Promise<DbPort | null> {
  const definition = sideStoreDefinition(name);
  const memory = options.path === ":memory:";
  const target = memory ? null : resolveDbTarget();
  if (target?.kind === "postgres") return openPostgresSideDb(name, definition.postgresSchema, target, options);
  if (!memory && options.onlyIfExists && !(await pathExists(options.path))) return null;
  if (!memory && !options.readOnly) {
    await mkdir(dirname(options.path), { recursive: true, ...(options.directoryMode === undefined ? {} : { mode: options.directoryMode }) });
  }
  const connection = options.readOnly
    ? new Database(options.path, { readonly: true, fileMustExist: true, timeout: options.busyTimeoutMs ?? DEFAULT_BUSY_TIMEOUT_MS })
    : new Database(options.path, { timeout: options.busyTimeoutMs ?? DEFAULT_BUSY_TIMEOUT_MS });
  try {
    if (!options.readOnly) {
      // 消した行の中身をゼロ埋めする。 migration の削除にも効くよう、 migration より前に設定する。
      connection.pragma("secure_delete = ON");
      if (!memory) connection.pragma("journal_mode = WAL");
      connection.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
    }
    const port = createSqliteDbPort(connection);
    if (!options.readOnly) {
      const latest = migrations.reduce((max, migration) => Math.max(max, migration.version), 0);
      await migrateOnPort(port, migrations, latest, options.nowMs ? { nowMs: options.nowMs } : {});
    }
    return port;
  } catch (error) {
    if (connection.open) connection.close();
    throw error;
  }
}

/** 別の保管庫を Postgres のスキーマで開く (Postgres の台帳を当てる)。 */
async function openPostgresSideDb(
  name: SideStoreName,
  schema: string,
  target: PostgresTarget,
  options: OpenSideDbOptions,
): Promise<DbPort | null> {
  const [{ openPostgresPort }, { SIDE_STORE_POSTGRES_MIGRATIONS }] = await Promise.all([
    import("../postgres/open-postgres.js"),
    import("../postgres/side-store-migrations.js"),
  ]);
  return openPostgresPort(target, {
    schema,
    ...(options.readOnly ? { readOnly: true } : { migrations: SIDE_STORE_POSTGRES_MIGRATIONS[name] }),
    ...(options.onlyIfExists ? { onlyIfSchemaExists: true as const } : {}),
  });
}

/** 掃除のあとに WAL を切り詰める (旧いページの写しを残さない)。 読み手に阻まれても失敗にしない。 */
export async function truncateSideDbWal(port: DbPort): Promise<void> {
  if (port.kind !== "sqlite" || port.closed) return;
  await port.query("PRAGMA wal_checkpoint(TRUNCATE)");
}
