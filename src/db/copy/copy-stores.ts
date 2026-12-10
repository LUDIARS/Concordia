/**
 * 写しの道具 (spec/feature/db-copy.md) が扱う保管庫と、 その SQLite の開き方。
 *
 * 保管庫は本体の DB (`concordia`) と 4 つの別の保管庫 (side-stores.ts の一覧)。 どれも同じ Postgres の DB へ写し、
 * 本体は既定のスキーマ、 別の保管庫は保管庫ごとのスキーマ (`postgresSchema`) に置く (spec/design/db-port.md §12.2)。
 *
 * SQLite は env (`CONCORDIA_DB_BACKEND`) を見ずに開く。 道具は運用者の env に何があっても、 渡されたファイルを SQLite と
 * して開く (`openSideDb`・`openDbPort` は env で Postgres を選びうるので使わない)。
 *
 * SRP: 保管庫の名前の一覧と、 SQLite のファイルを口で開くことだけ。
 */

import Database from "better-sqlite3";

import { applySecureDelete, WAL_JOURNAL_SIZE_LIMIT_BYTES } from "../index.js";
import { CONCORDIA_POSTGRES_FINGERPRINT, CONCORDIA_POSTGRES_MIGRATIONS } from "../postgres/concordia-migrations.js";
import { SIDE_STORE_POSTGRES_MIGRATIONS } from "../postgres/side-store-migrations.js";
import { SIDE_STORE_SQLITE_MIGRATIONS } from "../postgres/baseline-targets.js";
import { migrateOnPort, type PortMigration } from "../port-migrator.js";
import { createSqliteDbPort } from "../port/sqlite-driver.js";
import type { DbPort, TransactionLimits } from "../port/types.js";
import { applyMigrationsOnPort, configureConnection } from "../schema.js";
import { SIDE_STORES, type SideStoreName } from "../side-store/side-stores.js";

export type CopyStoreName = "concordia" | SideStoreName;

export const COPY_STORES: readonly CopyStoreName[] = Object.freeze(["concordia", ...SIDE_STORES.map((store) => store.name)]);

/** サービスを止めて走らせる道具なので、 トランザクションの上限を長くする (サービスの口の上限は変えない)。 */
export const COPY_TRANSACTION_LIMITS: TransactionLimits = Object.freeze({ maxDurationMs: 6 * 60 * 60_000, maxIdleMs: 10 * 60_000 });

export function isCopyStoreName(value: string): value is CopyStoreName {
  return (COPY_STORES as readonly string[]).includes(value);
}

/** Postgres のスキーマ。 本体は既定のスキーマ (null)。 */
export function postgresSchemaOf(store: CopyStoreName): string | null {
  if (store === "concordia") return null;
  return SIDE_STORES.find((definition) => definition.name === store)!.postgresSchema;
}

/** Postgres の台帳 (写す先を開くときに当てる)。 */
export function postgresMigrationsOf(store: CopyStoreName): { migrations: readonly PortMigration[]; expectedFingerprint: string | null } {
  if (store === "concordia") return { migrations: CONCORDIA_POSTGRES_MIGRATIONS, expectedFingerprint: CONCORDIA_POSTGRES_FINGERPRINT };
  return { migrations: SIDE_STORE_POSTGRES_MIGRATIONS[store], expectedFingerprint: null };
}

/** 渡された SQLite のファイルを読み取り専用の口で開く (migration は当てない)。 */
export function openSqliteReadOnly(path: string, limits: TransactionLimits = COPY_TRANSACTION_LIMITS): DbPort {
  const connection = new Database(path, { readonly: true, fileMustExist: true });
  try {
    connection.pragma("busy_timeout = 5000");
    return createSqliteDbPort(connection, { limits });
  } catch (error) {
    connection.close();
    throw error;
  }
}

/** 書ける口で開く (写す先の SQLite)。 migration は当てない。 */
export function openSqliteWritable(path: string, limits: TransactionLimits = COPY_TRANSACTION_LIMITS): DbPort {
  const connection = new Database(path, { fileMustExist: true });
  try {
    connection.pragma("busy_timeout = 5000");
    applySecureDelete(connection);
    connection.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
    return createSqliteDbPort(connection, { limits });
  } catch (error) {
    connection.close();
    throw error;
  }
}

/**
 * SQLite を作り、 その保管庫の SQLite の台帳を全部当てた口を返す。 `:memory:` は写しの基準 (表と列の一覧・
 * migration が入れた行) を読むため。 ファイルなら逆向きの写す先で、 アプリと同じ pragma で作る。
 */
export async function openMigratedSqlite(store: CopyStoreName, path: string, limits: TransactionLimits = COPY_TRANSACTION_LIMITS): Promise<DbPort> {
  const memory = path === ":memory:";
  const connection = new Database(path);
  try {
    applySecureDelete(connection);
    if (store === "concordia") configureConnection(connection);
    else if (!memory) connection.pragma("journal_mode = WAL");
    connection.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
    const port = createSqliteDbPort(connection, { limits });
    if (store === "concordia") {
      await applyMigrationsOnPort(port);
    } else {
      const migrations = SIDE_STORE_SQLITE_MIGRATIONS[store];
      const latest = migrations.reduce((max, migration) => Math.max(max, migration.version), 0);
      await migrateOnPort(port, migrations, latest);
    }
    return port;
  } catch (error) {
    if (connection.open) connection.close();
    throw error;
  }
}
